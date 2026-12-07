// Included by test_can_logic.cpp after the firmware and test helpers.
TEST_CASE("model routes preserve defaults and CAN-B ownership", "[routes]") {
    for (const ModelProfile* model : {&kProfileGeneric, &kProfileWpl13e, &kProfileWpl18e, &kProfileTtl33}) {
        for (uint16_t index : {0x0013, 0x0a06, 0x010e}) {
            auto r = resolveSignalRoute(*model, index, cm_manager);
            CHECK(r.writeMember == cm_manager);
            CHECK(r.readMember == cm_manager);
            CHECK(r.stateMember == cm_manager);
        }
    }
    for (uint16_t index : {0x0013, 0x0a06, 0x010e}) {
        auto r = resolveSignalRoute(kProfileWpl17, index, cm_manager);
        CHECK(r.writeMember == cm_kessel_canb);
        CHECK(r.readMember == cm_kessel_canb);
        CHECK(r.stateMember == cm_kessel_canb);
    }
    // WPL 10 AC (WPM3): the two DHW registers live on the display node (0x201) as well
    for (uint16_t index : {0x0013, 0x0a06}) {
        auto r = resolveSignalRoute(kProfileWpl10ac, index, cm_manager);
        CHECK(r.writeMember == cm_kessel_canb);
        CHECK(r.readMember == cm_kessel_canb);
        CHECK(r.stateMember == cm_kessel_canb);
    }
    auto room = resolveSignalRoute(kProfileWpl9, 0x0005, cm_manager);
    CHECK(room.writeMember == cm_manager);
    CHECK(room.readMember == cm_manager);
}

TEST_CASE("WPL9 DHW writes and feedback use CAN-B", "[routes]") {
    auto primary = resolveSignalRoute(kProfileWpl9, 0x0013, cm_manager);
    auto secondary = resolveSignalRoute(kProfileWpl9, 0x0a06, cm_manager);
    CHECK(primary.writeMember == cm_kessel_canb);
    CHECK(primary.readMember == cm_kessel_canb);
    CHECK(primary.stateMember == cm_kessel_canb);
    CHECK(secondary.writeMember == cm_kessel_canb);
    CHECK(secondary.readMember == cm_kessel_canb);
    CHECK(secondary.stateMember == cm_kessel_canb);
}

TEST_CASE("configured DHW commands send short and extended register frames", "[routes][can]") {
    const bool canb = kModel.canBDhwRoutes || kModel.canBRoutes;
    const uint8_t writeFirst = canb ? 0x40 : 0x90;
    const uint8_t writeSecond = canb ? 0x01 : 0x00;
    fake_can().sent.clear();
    writeConfiguredSignal(cm_manager, "EINSTELL_SPEICHERSOLLTEMP", "49");
    // WPM3 keeps both Einstell registers in sync: write+read for 0x0013 and 0x0a06
    REQUIRE(fake_can().sent.size() == (kModel.syncDhwSetpoints ? 4 : 2));
    CHECK(fake_can().sent[0] == std::vector<uint8_t>{writeFirst, writeSecond, 0x13, 0x01, 0xea, 0, 0});
    CHECK(fake_can().sent[1] == std::vector<uint8_t>{static_cast<uint8_t>(writeFirst + 1), writeSecond, 0x13, 0, 0, 0, 0});
    if (kModel.syncDhwSetpoints) {
        CHECK(fake_can().sent[2] == std::vector<uint8_t>{writeFirst, writeSecond, 0xfa, 0x0a, 0x06, 0x01, 0xea});
        CHECK(fake_can().sent[3] == std::vector<uint8_t>{static_cast<uint8_t>(writeFirst + 1), writeSecond, 0xfa, 0x0a, 0x06, 0, 0});
    }
    fake_can().sent.clear();
    // A different value: on the WPM3 the primary write above already set this register to 49
    writeConfiguredSignal(cm_manager, "EINSTELL_SPEICHERSOLLTEMP2", "48");
    REQUIRE(fake_can().sent.size() == 2);
    CHECK(fake_can().sent[0] == std::vector<uint8_t>{writeFirst, writeSecond, 0xfa, 0x0a, 0x06, 0x01, 0xe0});
    const uint8_t readFirst = static_cast<uint8_t>(writeFirst + 1);
    const uint8_t readSecond = writeSecond;
    CHECK(fake_can().sent[1] == std::vector<uint8_t>{readFirst, readSecond, 0xfa, 0x0a, 0x06, 0, 0});
}

TEST_CASE("WPL9 discovery uses subscribed CAN-B command and state topics", "[routes][mqtt]") {
    if (std::strcmp(HA_DEVICE_MODEL_STR, "wpl9") != 0) return;
    for (size_t i : {0U, 1U}) {
        resetDiscoveryState();
        publishWritableNumberDiscovery(writableNumbers[i], true);
        std::string payload = mqttFindPayload("homeassistant/number/heatingpump/");
        const std::string base = std::string("heatingpump/KESSEL_CANB/") + writableNumbers[i].signalName;
        CHECK(payload.find("\"command_topic\":\"" + base + "/set\"") != std::string::npos);
        CHECK(payload.find("\"state_topic\":\"" + base + "/state\"") != std::string::npos);
    }
}

TEST_CASE("WPL9 SG Ready adapter shares DHW destinations and keeps room writes", "[routes][can]") {
    if (std::strcmp(HA_DEVICE_MODEL_STR, "wpl9") != 0) return;
    EspHomeSgReadyIO adapter;
    pendingReadbackCount = 0;
    pacedWriteCount = 0;
    pacedSentBefore = false;
    fake_millis() = 1000;
    fake_can().sent.clear();
    adapter.writeCanSignal("EINSTELL_SPEICHERSOLLTEMP", "49");
    CHECK(fake_can().sent.empty());       // queued (#85)
    pacedWriteStep();
    REQUIRE(fake_can().sent.size() == 1);
    REQUIRE(pendingReadbackCount == 1);   // settled read-back on the same CAN-B member
    fake_millis() += READBACK_SETTLE_MS;
    pendingReadbackStep();
    REQUIRE(fake_can().sent.size() == 2);
    CHECK(fake_can().sent[0] == std::vector<uint8_t>{0x40, 1, 0x13, 1, 0xea, 0, 0});
    CHECK(fake_can().sent[1] == std::vector<uint8_t>{0x41, 1, 0x13, 0, 0, 0, 0});
    pacedWriteCount = 0;
    pendingReadbackCount = 0;
    fake_can().sent.clear();
    adapter.writeCanSignal("RAUMSOLLTEMP_I", "20");
    fake_millis() += PACED_WRITE_GAP_MS;
    pacedWriteStep();
    REQUIRE(fake_can().sent.size() == 1);
    fake_millis() += READBACK_SETTLE_MS;
    pendingReadbackStep();
    REQUIRE(fake_can().sent.size() == 2);
    CHECK(fake_can().sent[0][0] == 0x90);
    CHECK(fake_can().sent[1][0] == 0x91);
    pacedWriteCount = 0;
    pacedSentBefore = false;
    pendingReadbackCount = 0;
    fake_millis() = 0;
}

TEST_CASE("WPM3: a DHW setpoint change writes both Einstell registers", "[routes][can]") {
    if (!kModel.syncDhwSetpoints) return;
    // The ECO register is not a separate setting on this model
    CHECK_FALSE(writableNumberApplies("EINSTELL_SPEICHERSOLLTEMP2"));

    // MQTT path: write + read for 0x0013, then write + read for 0x0a06
    resetDiscoveryState();
    fake_can().sent.clear();
    CHECK(handleSetCommand("heatingpump/KESSEL_CANB/EINSTELL_SPEICHERSOLLTEMP/set", "49"));
    REQUIRE(fake_can().sent.size() == 4);
    CHECK(fake_can().sent[0][2] == 0x13);
    CHECK(fake_can().sent[2][2] == 0xfa);
    CHECK(fake_can().sent[2][3] == 0x0a);
    CHECK(fake_can().sent[2][4] == 0x06);

    // Repeating the same command costs nothing
    fake_can().sent.clear();
    CHECK(handleSetCommand("heatingpump/KESSEL_CANB/EINSTELL_SPEICHERSOLLTEMP/set", "49"));
    CHECK(fake_can().sent.empty());

    // SG Ready path queues both registers on the WPM3 member
    EspHomeSgReadyIO adapter;
    pacedWriteCount = 0;
    pendingReadbackCount = 0;
    adapter.writeCanSignal("EINSTELL_SPEICHERSOLLTEMP", "50");
    REQUIRE(pacedWriteCount == 2);
    CHECK(pacedWrites[0].ei->Index == 0x0013);
    CHECK(pacedWrites[1].ei->Index == 0x0a06);
    CHECK(pacedWrites[0].writeCm == &CanMembers[cm_kessel_canb]);
    CHECK(pacedWrites[1].writeCm == &CanMembers[cm_kessel_canb]);
    pacedWriteCount = 0;
    pendingReadbackCount = 0;
    resetDiscoveryState();
}

// ============================================================================
// Write suppression: a repeated command costs no CAN frames (#37)
// ============================================================================

TEST_CASE("writes: an unchanged value is not sent again", "[write]") {
    resetDiscoveryState();
    fake_can().sent.clear();
    writeConfiguredSignal(cm_manager, "RAUMSOLLTEMP_I", "21.5");
    REQUIRE(fake_can().sent.size() == 2);   // write + read-back
    const uint32_t commands = writeCommands;
    const uint32_t skipped = writeSkipped;

    fake_can().sent.clear();
    writeConfiguredSignal(cm_manager, "RAUMSOLLTEMP_I", "21.5");
    CHECK(fake_can().sent.empty());
    CHECK(writeSkipped == skipped + 1);
    CHECK(writeCommands == commands);

    writeConfiguredSignal(cm_manager, "RAUMSOLLTEMP_I", "22.0");
    CHECK(fake_can().sent.size() == 2);
    CHECK(writeCommands == commands + 1);
}

TEST_CASE("writes: values compare as encoded on the bus", "[write]") {
    resetDiscoveryState();
    fake_can().sent.clear();
    writeConfiguredSignal(cm_manager, "RAUMSOLLTEMP_I", "21");
    REQUIRE(fake_can().sent.size() == 2);
    fake_can().sent.clear();
    writeConfiguredSignal(cm_manager, "RAUMSOLLTEMP_I", "21.0");
    CHECK(fake_can().sent.empty());   // same encoded value
}

TEST_CASE("writes: a received value resets the baseline", "[write]") {
    resetDiscoveryState();
    fake_can().sent.clear();
    writeConfiguredSignal(cm_manager, "RAUMSOLLTEMP_I", "21.5");
    // Change at the panel: the next broadcast/read-back reports 19.0
    updateSensor(CanMembers[cm_manager], GetElsterIndex("RAUMSOLLTEMP_I"), "19.0");
    fake_can().sent.clear();
    writeConfiguredSignal(cm_manager, "RAUMSOLLTEMP_I", "21.5");
    CHECK(fake_can().sent.size() == 2);
}

TEST_CASE("writes: SG Ready does not queue an unchanged value", "[write][sgready]") {
    resetDiscoveryState();
    sgReadyIO.writeCanSignal("RAUMSOLLTEMP_I", "21.0");
    CHECK(pacedWriteCount == 1);
    pacedWriteCount = 0;
    sgReadyIO.writeCanSignal("RAUMSOLLTEMP_I", "21.0");
    CHECK(pacedWriteCount == 0);
    updateSensor(CanMembers[cm_manager], GetElsterIndex("RAUMSOLLTEMP_I"), "19.0");
    sgReadyIO.writeCanSignal("RAUMSOLLTEMP_I", "21.0");
    CHECK(pacedWriteCount == 1);
    pacedWriteCount = 0;
    pendingReadbackCount = 0;
    resetDiscoveryState();
}
