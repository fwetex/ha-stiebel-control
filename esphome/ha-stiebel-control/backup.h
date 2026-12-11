/*
 * backup.h - snapshot and restore of the writable heat pump settings over MQTT.
 *
 * Problem: every tuned setpoint lives in the WPM on the CAN bus. After a device
 * replacement, a WPM reset or a service visit the state is gone. The backup
 * snapshots the writable settings exactly as they were last shown to Home
 * Assistant (the publish-on-change state cache of mqtt_publish.h); the restore
 * writes them back through the paced write queue (paced_writes.h), one at a
 * time with a verified read-back (#85 lost back-to-back writes).
 *
 * Topics:
 *   <root>/backup/get      any payload   -> <root>/backup/data     JSON snapshot
 *   <root>/backup/restore  JSON snapshot -> <root>/backup/progress  per-write progress, final summary
 *
 * Snapshot format: one flat JSON object, key "<MEMBER>/<SIGNAL>" with the state topic's
 * member, value as a number or a quoted string. Select labels are stored exactly as
 * Home Assistant shows them and mapped back on restore (wpmProgramProtocolValue()).
 *
 * SG Ready values are excluded on both paths: they live on the ESP (NVS originals,
 * sg_ready_io.h), not in the WPM, and restoring them would race the SG Ready
 * state machine. Rows the model does not apply (writableNumberApplies()) are
 * skipped, so a snapshot taken on one model restores on another without writing
 * unknown registers. Values the device reported as unknown (-255) are skipped:
 * writing them back would clamp a placeholder to a real limit.
 *
 * The restore validates every row before writing and queues up to the paced
 * queue's capacity; as completed writes free slots, the next rows queue in
 * (pacedWriteDone hook). Progress goes out per completed write; the final
 * summary reports ok/failed/skipped.
 *
 * While a restore is active, other paced writers (SG Ready, time programs)
 * would skew the progress counts by at most those few entries; a second
 * restore command is refused until the running one finishes.
 *
 * Uses the ESPHome API (id(), millis(), ESP_LOGx) from main.cpp, or tests/esphome_stubs.h.
 */

#ifndef BACKUP_H
#define BACKUP_H

#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <string>
#include <utility>
#include <vector>
#include "paced_writes.h"  // queuePacedWrite, pacedWriteDone hook
#include "set_commands.h"  // memberFromName, wpmProgramProtocolValue, writables, can_io

// ============================================================================
// SNAPSHOT (backup/get -> backup/data)
// ============================================================================

// Numeric values go out bare, anything else (select labels) as a JSON string.
inline void backupAppendValue(std::string& out, const char* member, const char* signal, const char* value) {
    char key[96];
    snprintf(key, sizeof(key), "%s/%s", member, signal);
    if (!out.empty()) out += ",";
    out += "\"";
    out += key;
    out += "\":";
    if (value[strspn(value, "-+.eE0123456789")] == '\0') {
        out += value;
    } else {
        out += "\"";
        out += value;
        out += "\"";
    }
}

inline void backupGetCommand(const std::string& /*payload*/) {
    std::string out;
    char value[24];
    for (size_t i = 0; i < WRITABLE_NUMBER_COUNT; i++) {
        const WritableNumberConfig& c = writableNumbers[i];
        if (!writableNumberApplies(c)) continue;
        if (strncmp(c.signalName, "SG_READY_", 9) == 0) continue;
        // The state topic's member: discovery follows state ownership, which may
        // differ from the table owner (model routing, e.g. WPL 10 AC DHW on CAN-B).
        const CanMember* cm = getWritableNumberMember(c);
        if (!mqttCachedState(*cm, c.signalName, value, sizeof(value))) continue;
        if (strcmp(value, "-255") == 0) continue;  // the device reported unknown
        backupAppendValue(out, cm->Name, c.signalName, value);
    }
    for (size_t i = 0; i < WRITABLE_SELECT_COUNT; i++) {
        const WritableSelectConfig& c = writableSelects[i];
        if (strncmp(c.signalName, "SG_READY_", 9) == 0) continue;
        const CanMember& cm = CanMembers[c.member];
        if (!mqttCachedState(cm, c.signalName, value, sizeof(value))) continue;
        if (strcmp(value, "-255") == 0) continue;
        backupAppendValue(out, cm.Name, c.signalName, value);
    }
    if (out.empty())
        ESP_LOGW("BACKUP", "no writable values known yet - nothing to snapshot");
    else
        out = "{" + out + "}";
    mqttPublish(HA_TOPIC_ROOT "/backup/data", out.c_str(), out.size(), false);
}

// ============================================================================
// RESTORE (backup/restore with the backup/data payload -> backup/progress)
// ============================================================================

// Parses the flat snapshot: {"MEMBER/SIGNAL":value,...}, values as numbers or quoted
// strings (no escapes - select labels contain none). Returns false on malformed input.
inline bool backupParsePayload(const std::string& payload,
                               std::vector<std::pair<std::string, std::string>>& out) {
    size_t pos = 0;
    auto skipWs = [&]() {
        while (pos < payload.size() && (payload[pos] == ' ' || payload[pos] == '\t' || payload[pos] == '\n' ||
                                        payload[pos] == '\r'))
            pos++;
    };
    skipWs();
    if (pos >= payload.size() || payload[pos] != '{') return false;
    pos++;
    skipWs();
    if (pos < payload.size() && payload[pos] == '}') return true;  // empty snapshot
    while (true) {
        skipWs();
        if (pos >= payload.size() || payload[pos] != '"') return false;
        pos++;
        const size_t keyStart = pos;
        while (pos < payload.size() && payload[pos] != '"') pos++;
        if (pos >= payload.size()) return false;
        const std::string key = payload.substr(keyStart, pos - keyStart);
        pos++;
        skipWs();
        if (pos >= payload.size() || payload[pos] != ':') return false;
        pos++;
        skipWs();
        if (pos >= payload.size()) return false;
        std::string value;
        if (payload[pos] == '"') {
            pos++;
            const size_t valStart = pos;
            while (pos < payload.size() && payload[pos] != '"') pos++;
            if (pos >= payload.size()) return false;
            value = payload.substr(valStart, pos - valStart);
            pos++;
        } else {
            const size_t valStart = pos;
            while (pos < payload.size() && payload[pos] != ',' && payload[pos] != '}') pos++;
            if (pos == valStart) return false;
            value = payload.substr(valStart, pos - valStart);
            const size_t b = value.find_first_not_of(" \t\r\n");
            const size_t e = value.find_last_not_of(" \t\r\n");
            value = b == std::string::npos ? "" : value.substr(b, e - b + 1);
            if (value.empty()) return false;
        }
        out.push_back({key, value});
        skipWs();
        if (pos < payload.size() && payload[pos] == ',') {
            pos++;
            continue;
        }
        return pos < payload.size() && payload[pos] == '}';
    }
}

// Resolves and validates one restore row against the writable tables. With queue =
// false this is the dry run for the validation pass; with queue = true the value
// goes into the paced write queue. Numbers are only accepted within the learned
// device range (#79), like the set command; selects must name one of their options,
// or TranslateString() would refuse the write later and the paced write would burn
// its tries on it.
inline bool backupRestoreRow(const std::string& memberName, const std::string& signalName,
                             const std::string& value, bool queue) {
    CanMemberType member;
    if (!memberFromName(memberName, member)) return false;
    for (size_t i = 0; i < WRITABLE_NUMBER_COUNT; i++) {
        const WritableNumberConfig& c = writableNumbers[i];
        if (signalName != c.signalName || !numberAcceptsMember(c, member)) continue;
        if (strncmp(c.signalName, "SG_READY_", 9) == 0) return false;
        if (!writableNumberApplies(c)) return false;
        char* end;
        const float v = strtof(value.c_str(), &end);
        const int limitIdx = writableNumberIndex(c);
        const float rangeMin = limitIdx >= 0 ? writableNumberMin(limitIdx) : c.min;
        const float rangeMax = limitIdx >= 0 ? writableNumberMax(limitIdx) : c.max;
        if (end == value.c_str() || *end != '\0' || v < rangeMin - 0.001f || v > rangeMax + 0.001f) return false;
        if (!queue) return true;
        const ElsterIndex* ei = GetElsterIndex(c.signalName);
        const SignalRoute route = resolveSignalRoute(ei->Index, c.member);
        return queuePacedWrite(&CanMembers[route.writeMember], &CanMembers[route.readMember], ei, value.c_str());
    }
    for (size_t i = 0; i < WRITABLE_SELECT_COUNT; i++) {
        const WritableSelectConfig& c = writableSelects[i];
        if (signalName != c.signalName || c.member != member) continue;
        if (strncmp(c.signalName, "SG_READY_", 9) == 0) return false;
        bool known = false;
        for (size_t o = 0; o < c.optionCount; o++)
            if (value == c.options[o]) {
                known = true;
                break;
            }
        if (!known) return false;
        if (!queue) return true;
        const ElsterIndex* ei = GetElsterIndex(c.signalName);
        const char* protocolValue = wpmProgramProtocolValue(c.signalName, value);
        return queuePacedWrite(&CanMembers[c.member], &CanMembers[c.member], ei, protocolValue);
    }
    return false;
}

struct BackupRestoreJob {
    std::vector<std::pair<std::string, std::string>> rows;  // accepted "<MEMBER>/<SIGNAL>", value
    size_t next = 0;                                        // next accepted row to queue
    size_t total = 0;                                       // accepted rows
    size_t done = 0;                                        // completed writes (ok or failed)
    size_t okCount = 0;
    size_t failedCount = 0;
    size_t skippedCount = 0;
    bool active = false;
};
static BackupRestoreJob backupRestore;

inline void backupProgressPublish(const char* format, ...) {
    char buf[192];
    va_list args;
    va_start(args, format);
    vsnprintf(buf, sizeof(buf), format, args);
    va_end(args);
    mqttPublish(HA_TOPIC_ROOT "/backup/progress", buf, strlen(buf), false);
}

inline void backupQueueNextRows() {
    while (backupRestore.next < backupRestore.rows.size() &&
           pacedWriteCount < PACED_WRITE_QUEUE_LEN) {
        const auto& [key, value] = backupRestore.rows[backupRestore.next];
        backupRestore.next++;
        const size_t slash = key.find('/');
        const bool queued =
            slash != std::string::npos &&
            backupRestoreRow(key.substr(0, slash), key.substr(slash + 1), value, true);
        if (!queued) {  // defensive: the free-slot check above makes this unreachable
            backupRestore.failedCount++;
            backupRestore.done++;
            backupProgressPublish(
                "{\"op\":\"restore\",\"done\":%u,\"of\":%u,\"last\":\"%s\",\"status\":\"failed\"}",
                (unsigned)backupRestore.done, (unsigned)backupRestore.total, key.c_str());
        }
    }
}

// paced_writes hook: called once a queued write left the queue, with ok = the
// settled read-back matched. Also runs for paced writes queued by other modules;
// while a restore is active that skews the counts by at most those few entries.
inline void backupPacedWriteDone(const CanMember& cm, const ElsterIndex& ei, bool ok) {
    if (!backupRestore.active) return;
    backupRestore.done++;
    if (ok)
        backupRestore.okCount++;
    else
        backupRestore.failedCount++;
    backupProgressPublish("{\"op\":\"restore\",\"done\":%u,\"of\":%u,\"last\":\"%s/%s\",\"status\":\"%s\"}",
                          (unsigned)backupRestore.done, (unsigned)backupRestore.total, cm.Name, ei.Name,
                          ok ? "ok" : "failed");
    if (backupRestore.done >= backupRestore.total) {
        backupProgressPublish("{\"op\":\"restore\",\"total\":%u,\"ok\":%u,\"failed\":%u,\"skipped\":%u}",
                              (unsigned)backupRestore.total, (unsigned)backupRestore.okCount,
                              (unsigned)backupRestore.failedCount, (unsigned)backupRestore.skippedCount);
        backupRestore.active = false;
        pacedWriteDone = nullptr;
        return;
    }
    backupQueueNextRows();
}

inline void backupRestoreCommand(const std::string& payload) {
    if (backupRestore.active) {
        ESP_LOGW("BACKUP", "restore already running, refusing a second one");
        backupProgressPublish("{\"op\":\"restore\",\"error\":\"busy\"}");
        return;
    }
    backupRestore = BackupRestoreJob{};
    std::vector<std::pair<std::string, std::string>> parsed;
    if (!backupParsePayload(payload, parsed)) {
        ESP_LOGW("BACKUP", "malformed restore payload (%u bytes)", (unsigned)payload.size());
        backupProgressPublish("{\"op\":\"restore\",\"error\":\"malformed payload\"}");
        return;
    }
    // Validation pass: keep the rows this model accepts, reject the rest upfront.
    for (const auto& [key, value] : parsed) {
        const size_t slash = key.find('/');
        if (slash != std::string::npos &&
            backupRestoreRow(key.substr(0, slash), key.substr(slash + 1), value, false))
            backupRestore.rows.push_back({key, value});
        else
            backupRestore.skippedCount++;
    }
    backupRestore.total = backupRestore.rows.size();
    backupProgressPublish("{\"op\":\"restore\",\"accepted\":%u,\"skipped\":%u}",
                          (unsigned)backupRestore.total, (unsigned)backupRestore.skippedCount);
    if (backupRestore.total == 0) return;
    backupRestore.active = true;
    pacedWriteDone = backupPacedWriteDone;
    backupQueueNextRows();
}

#endif  // BACKUP_H
