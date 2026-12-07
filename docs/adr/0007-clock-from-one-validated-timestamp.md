# ADR-0007: The heat pump clock is set from one validated timestamp

- **Status:** Accepted
- **Date:** 2026-12-08

## Context

The WPM clock drifts and has to be corrected from Home Assistant. Until now the firmware exposed
two `homeassistant` text sensors bound to the HA `input_datetime.heatingpump_date` /
`input_datetime.heatingpump_time` helpers and two template buttons ("Update Datum",
"Update Uhrzeit") that passed those states to `updateDate()` / `updateTime()`. Setting the clock
therefore took two helpers, four entities and two button presses, and the only sensible target is
Home Assistant's current time.

Those two functions did not check their input. They sliced the payload at fixed offsets
(`str_time + 3`, `str_time + 6`, `str_date + 5`, …) and let `TranslateString()` parse digits up to
the first non-digit, so a truncated or empty payload was written as some unintended number instead
of being refused; a `nullptr` payload crashed the firmware. The fork's `main` had already replaced
the two buttons with one "now" button for the same reason.

## Decision

We will set the clock from one timestamp and validate it before anything is written.

- The template button **"WPM Datum & Uhrzeit übernehmen"** reads `id(wpm_time)`
  (`time: platform: homeassistant`), formats `YYYY-MM-DD HH:MM:SS` and calls `updateDateTime()`.
  It writes nothing while the system time is not synchronized and is hidden with `read_only: "true"`.
- `updateDateTime()` trims surrounding whitespace, requires the exact 19-character layout, validates
  date and time **both** before writing (so an invalid time never leaves the date half-written) and
  delegates to the existing `updateDate()` / `updateTime()`.
- `isValidDateString()` / `isValidTimeString()` live in `can_io.h` (the module that owns the
  clock/date writes) and are enforced by `updateDate()` / `updateTime()` themselves, so every caller
  is covered, not only the new one. The date check includes the month's day count and leap years.
- The MQTT topic `<device_name>/datetime/set` takes the same payload for scripts and automations.
  It does not use the `<root>/<A>/<B>/set` namespace, which is reserved for single signals.
- The two `homeassistant` text sensors, the two old buttons and the now unused
  `packages/ha_stiebel_control.yaml` (the `input_datetime` helpers) are removed.
- There is no built-in schedule. A Home Assistant automation presses the button, for example daily
  at 03:00.
- No explicit `timezone` is configured: Home Assistant pushes its real zone with every time sync
  (HA 2026.3+) and ESPHome applies it only when the configuration leaves `timezone` unset
  (`homeassistant/time/__init__.py` defines `USE_HOMEASSISTANT_TIMEZONE` in that case). The build
  machine's detected zone is the fallback before the first sync and for older HA versions.

## Consequences

- Setting the clock is one button press (or one MQTT message) with no HA helper setup.
- Home Assistant loses four entities: the two text sensors and `button.<device>_update_datum` /
  `button.<device>_update_uhrzeit`. Automations that pressed them must use the new button; the
  helpers in `packages/ha_stiebel_control.yaml` can be deleted from the HA configuration.
- WPMW II managers keep working through the existing branches in `updateDate()` / `updateTime()`
  (`UHRZEIT`, `DATUM` + `JAHR`); other managers get `STUNDE`/`MINUTE`/`SEKUNDE` and
  `JAHR`/`MONAT`/`TAG`. On a WPM3 the individual-register path is only verified by the hardware
  test that accompanies this decision, not by an earlier report.
- The validation is a pure function and runs twice on the `updateDateTime()` path; that is
  deliberate defence in depth and costs no measurable time.
- Follow-up work: a verified `UHRZEIT`/`DATUM` write path for a WPM3 if its display rejects the
  individual registers.

## Alternatives considered

- **Keep the two buttons and helpers.** Rejected: two presses for one value, four redundant
  entities and a permanent invitation to write a truncated payload.
- **Automatic daily sync in the firmware.** Rejected for now: it writes to the heat pump without a
  user action, and a Home Assistant automation that presses the button is more flexible and keeps
  this change to one topic.
- **Validate only in the new entry point.** Rejected: it would leave the old and any future caller
  unsafe for an input that comes from outside the firmware.
- **An explicit `timezone` substitution.** Rejected: setting `timezone` makes ESPHome ignore the
  zone Home Assistant pushes, so every user would have to keep the substitution correct themselves.
