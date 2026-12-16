#pragma once

#include <atomic>
#include <esp_system.h>
#include "hcp_protocol.h"
#include "hcp_port.h"

// workaround as my Supramatic did not Report the Status 0x0A when it's en vent Position
// When the door is at position 0x08 and not moving Status get changed to Ventig.
#define VENT_POS 0x08

extern AppConfig appConfig;

TaskHandle_t modBusTask;
void modbusServeTask(void *parameter);

class HoermannCommand {
   public:
    static const HoermannCommand STARTOPENDOOR;
    static const HoermannCommand STARTCLOSEDOOR;
    static const HoermannCommand STARTSTOPDOOR;
    static const HoermannCommand STARTOPENDOORHALF;
    static const HoermannCommand STARTVENTPOSITION;
    static const HoermannCommand STARTTOGGLELAMP;
    static const HoermannCommand WAITING;

   public:
    uint16_t commandRegPlus2Value;
    uint16_t commandEndPlus2Value;
    uint16_t commandRegPlus3Value;
    uint16_t commandEndPlus3Value;

   private:
    HoermannCommand(
        uint16_t commandRegPlus2Value,
        uint16_t commandEndPlus2Value,
        uint16_t commandRegPlus3Value,
        uint16_t commandEndPlus3Value) {
        this->commandRegPlus2Value = commandRegPlus2Value;
        this->commandEndPlus2Value = commandEndPlus2Value;
        this->commandRegPlus3Value = commandRegPlus3Value;
        this->commandEndPlus3Value = commandEndPlus3Value;
    }
};

// arg1,arg4> command start value
// arg2,arg5> command end   value
const HoermannCommand HoermannCommand::STARTOPENDOOR = HoermannCommand(0x0210, 0x0110, 0x0000, 0x0000);  // Typo 0201
const HoermannCommand HoermannCommand::STARTCLOSEDOOR = HoermannCommand(0x0220, 0x0120, 0x0000, 0x0000);
const HoermannCommand HoermannCommand::STARTSTOPDOOR = HoermannCommand(0x0240, 0x0140, 0x0000, 0x0000);
const HoermannCommand HoermannCommand::STARTOPENDOORHALF = HoermannCommand(0x0200, 0x0100, 0x0400, 0x0400);
const HoermannCommand HoermannCommand::STARTVENTPOSITION = HoermannCommand(0x0200, 0x0100, 0x4000, 0x4000);
const HoermannCommand HoermannCommand::STARTTOGGLELAMP = HoermannCommand(0x0100, 0x0800, 0x0200, 0x0200);
const HoermannCommand HoermannCommand::WAITING = HoermannCommand(0x0000, 0x0000, 0x0000, 0x0000);

class HoermannState {
   public:
    enum State {
        OPEN,
        OPENING,
        CLOSED,
        CLOSING,
        HALFOPEN,
        MOVE_VENTING,
        VENT,
        MOVE_HALF,
        STOPPED
    };

    float targetPosition = 0;
    float currentPosition = 0;
    bool lightOn = false;
    State state = CLOSED;
    const char *translatedState = "not connected";
    const char *coverState = "not connected";
    bool changed = false;

    void setTargetPosition(float targetPosition) {
        this->targetPosition = targetPosition;
        this->changed = true;
    }
    void setCurrentPosition(float currentPosition) {
        this->currentPosition = currentPosition;
        this->changed = true;
    }
    void setLigthOn(bool lightOn) {
        this->lightOn = lightOn;
        this->changed = true;
    }
    void clearChanged() {
        this->changed = false;
    }
    void setState(State state) {
        this->state = state;
        this->translatedState = translateState(state);
        this->coverState = translateCoverState(state);
        this->changed = true;
    }
   private:
    static const char *translateState(State stateCode) {
        switch (stateCode) {
            case State::OPENING:
                return "opening";
            case State::CLOSING:
                return "closing";
            case State::OPEN:
                return "open";
            case State::CLOSED:
                return "closed";
            case State::HALFOPEN:
                return "open h";
            case State::MOVE_VENTING:
                return "opening v";
            case State::MOVE_HALF:
                return "opening h";
            case State::VENT:
                return "venting";
            default:
                return "stopped";
        }
    }
    const char *translateCoverState(State stateCode) const {
        switch (stateCode) {
            case State::OPENING:
                return "opening";
            case State::CLOSING:
                return "closing";
            case State::OPEN:
                return "open";
            case State::CLOSED:
                return "closed";
            case State::HALFOPEN:
                return "open";
            case State::MOVE_VENTING:
                return "opening";
            case State::MOVE_HALF:
                return "opening";
            case State::VENT:
                return "open";
            default:
                if (this->currentPosition == this->targetPosition && this->currentPosition == 0.0f) {
                    return "closed";
                } else if (this->currentPosition == this->targetPosition && this->currentPosition > 0.0f) {
                    return "open";
                } else {
                    return "stopped";
                }
        }
    }
};

// Keep only the pause result across a planned software restart. RAM history
// and pending operations must never be restored on boot.
RTC_NOINIT_ATTR static uint32_t previousPause;
static constexpr uint32_t pauseMagic = 0x48435000;

class HoermannGarageEngine : private HcpSession<HoermannCommand> {
   public:
    HoermannState *state = new HoermannState();

    void setup() {
        Preferences cache;
        if (cache.begin("deviceSettings", true)) {
            const String saved = cache.getString("driveSerial", "");
            if (identity.restore(saved.c_str())) strcpy(savedSerial, identity.serial);
            cache.end();
        }
        gateway = appConfig.hcpBus.gateway;
        address = appConfig.hcpBus.address;
        if (esp_reset_reason() == ESP_RST_SW && (previousPause & 0xffffff00) == pauseMagic)
            lastPause = static_cast<HcpPause>(previousPause & 0xff);
        previousPause = 0;
        link.startedAt = nowMs();
        xTaskCreatePinnedToCore(modbusServeTask, "HcpTask", 6144, nullptr,
                                configMAX_PRIORITIES - 2, &modBusTask, 1);
    }

    void serve() {
        startPort();
        while (!stopRequested) handleModbus();
        digitalWrite(RS_EN, LOW);
        stopped = true;
        vTaskDelete(nullptr);
    }

    void preparePause() {
        portENTER_CRITICAL(&mux);
        if (pause != HcpPause::Idle) {
            portEXIT_CRITICAL(&mux);
            return;
        }
        prepare(nowMs(), appConfig.hcpPause);
        const uint64_t deadline = nowMs() + 800;
        for (;;) {
            if (pause != HcpPause::Requested && pause != HcpPause::Sent) break;
            if (nowMs() >= deadline) {
                pause = HcpPause::Timeout;
                break;
            }
            portEXIT_CRITICAL(&mux);
            vTaskDelay(pdMS_TO_TICKS(10));
            portENTER_CRITICAL(&mux);
        }
        // Give the master time to stop polling us. Broadcasts may continue.
        const uint64_t settleUntil = nowMs() + 1500;
        while (pause == HcpPause::Confirmed && nowMs() < settleUntil &&
               HcpLink::recent(nowMs(), link.lastPoll, 150)) {
            portEXIT_CRITICAL(&mux);
            vTaskDelay(pdMS_TO_TICKS(10));
            portENTER_CRITICAL(&mux);
        }
        lastPause = pause;
        previousPause = pauseMagic | static_cast<uint8_t>(lastPause);
        portEXIT_CRITICAL(&mux);
    }

    void stopForRestart() {
        // The bus task finishes any TX and releases DE itself before reset.
        stopRequested = true;
        const uint64_t deadline = nowMs() + 50;
        while (modBusTask && !stopped && nowMs() < deadline)
            vTaskDelay(pdMS_TO_TICKS(1));
    }

    void cancelPause() {
        portENTER_CRITICAL(&mux);
        previousPause = 0;
        pause = HcpPause::Idle;
        portEXIT_CRITICAL(&mux);
    }

    void handleModbus() {
        using HcpFrame::Result;
        const auto result = port.receive(address);
        const auto *p = port.bytes;
        const bool request = result == Result::Request;
        const bool unicast = request && p[1] == 0x17;
        HcpReply response;
        uint32_t us = 0;
        const bool timely = !unicast || (port.available(us) && us < 10000);

        portENTER_CRITICAL(&mux);
        const uint64_t now = nowMs();
        tick(now);
        if (pause != HcpPause::Idle) history.connected = false;
        auto &sample = history.tick(now, pause == HcpPause::Idle && link.ready(now));
        if (result != Result::Idle) link.lastByte = now;
        if (result == Result::CrcError) { ++link.crcErrors; ++sample.crc; }
        if (port.error) { ++timing.uartErrors; ++sample.uart; }
        else if (result == Result::Malformed) { ++link.malformed; ++sample.invalid; }
        if (request || result == Result::Other) link.lastFrame = now;
        if (updateInProgress || port.error || result == Result::CrcError ||
            result == Result::Malformed || (unicast && !timely)) interruptDiagnostics();
        if (request && !unicast) {
            onStatus(p, now);
            ++sample.status;
        } else if (unicast && timely) {
            reply(p, now, response);
            if (p[12] == 3 && p[9] == 2 && p[5] == 8) ++sample.polls;
        }
        const bool recover = !request && pause == HcpPause::Idle && link.recoverIfDue(now);
        portEXIT_CRITICAL(&mux);

        if (unicast) {
            // Time from estimated final stop bit to TX handoff, including RX
            // silence and scheduler delay. Count late attempts even if dropped.
            const bool available = port.available(us);
            const bool send = timely && available && us < 10000;
            const bool sent = send && port.send(response.bytes, response.size);
            portENTER_CRITICAL(&mux);
            timing.record(us, sample);
            if (!sent) {
                interruptDiagnostics();
                ++timing.dropped;
                ++sample.dropped;
                if (send) { ++timing.uartErrors; ++sample.uart; }
                if (slot.pending) {
                    ++link.expired;
                    slot = HcpSlot<HoermannCommand>();
                }
            } else if (response.confirms && pause == HcpPause::Sent) {
                pause = HcpPause::Confirmed;
            }
            portEXIT_CRITICAL(&mux);
        } else if (request) {
            position = onDoorPositonChanged(position, (p[9] << 8) | p[10]);
            movement = onCurrentStateChanged(movement, (p[11] << 8) | p[12]);
            const bool light = (p[20] & 0x10) != 0;
            if (state->lightOn != light) state->setLigthOn(light);
        }
        if (recover) startPort();
    }

    bool requestStatistics() {
        portENTER_CRITICAL(&mux);
        const bool accepted = !updateInProgress && refreshStatistics(nowMs());
        portEXIT_CRITICAL(&mux);
        return accepted;
    }

    HcpStatistics::Snapshot driveStatistics() {
        portENTER_CRITICAL(&mux);
        const auto snapshot = statistics.complete;
        portEXIT_CRITICAL(&mux);
        return snapshot;
    }

    bool requestClock() {
        portENTER_CRITICAL(&mux);
        const bool accepted = !updateInProgress && refreshClock(nowMs());
        portEXIT_CRITICAL(&mux);
        return accepted;
    }

    bool requestFaults() {
        portENTER_CRITICAL(&mux);
        const bool accepted = !updateInProgress && refreshFaults(nowMs());
        portEXIT_CRITICAL(&mux);
        return accepted;
    }

    bool requestIdentity() {
        portENTER_CRITICAL(&mux);
        const bool accepted = !updateInProgress && refreshIdentity(nowMs());
        portEXIT_CRITICAL(&mux);
        return accepted;
    }

    // Logging and string formatting run on the main loop, never before a reply.
    void reportEvents() {
        static uint32_t reportedRecoveries = 0;
        static uint64_t scan = 0;
        static bool lost = false;
        portENTER_CRITICAL(&mux);
        const auto snapshot = link;
        const uint64_t now = nowMs();
        if (!updateInProgress) scheduleDiagnostics(now);
        const bool nextEvent = reportedEvents != identity.eventCount;
        HcpIdentity::Event event = {};
        if (nextEvent) {
            if (identity.eventCount - reportedEvents > HcpIdentity::HISTORY)
                reportedEvents = identity.eventCount - HcpIdentity::HISTORY;
            event = identity.events[reportedEvents++ % HcpIdentity::HISTORY];
        }
        char pendingSerial[sizeof(savedSerial)] = {};
        // Let the follow-up version transfer finish before touching flash.
        if (identity.live && now - identity.confirmedAt >= 1500 &&
            now >= nextCacheTry && canReadIdentity(now) &&
            strcmp(identity.serial, savedSerial) != 0)
            strcpy(pendingSerial, identity.serial);
        portEXIT_CRITICAL(&mux);
        if (nextEvent) {
            logger(String("Identity ") + (event.sub == 12 ? "SN " : "FW ") + event.result +
                   " count=" + String(event.counter) + " bytes=" + String(event.length), "HCP", LOG_INFO);
        }
        if (pendingSerial[0] && !updateInProgress) {
            // Use a private Preferences handle. Never share the HTTP handler's open namespace.
            Preferences cache;
            const bool stored = cache.begin("deviceSettings") &&
                                cache.putString("driveSerial", pendingSerial) == strlen(pendingSerial);
            cache.end();
            if (stored) {
                portENTER_CRITICAL(&mux);
                strcpy(savedSerial, pendingSerial);
                portEXIT_CRITICAL(&mux);
            } else {
                nextCacheTry = now + 60000;
                logger("Could not save drive serial number", "HCP", LOG_WARNING);
            }
        }
        if (scan != snapshot.lastScan) {
            scan = snapshot.lastScan;
            logger("Bus scan received", "HCP", LOG_INFO);
        }
        if (reportedRecoveries != snapshot.recoveries) {
            reportedRecoveries = snapshot.recoveries;
            if (!lost) logger("HCP timeout, restarting UART", "HCP", LOG_WARNING);
            lost = true;
        }
        if (lost && snapshot.ready(nowMs())) {
            logger("Status and command polls restored", "HCP", LOG_WARNING);
            lost = false;
        }
    }

    HcpFaults::Snapshot faultHistory() {
        portENTER_CRITICAL(&mux);
        const auto snapshot = faults.complete;
        portEXIT_CRITICAL(&mux);
        return snapshot;
    }

    const char *driveModel() {
        portENTER_CRITICAL(&mux);
        const char *model = identity.confirmedModel();
        portEXIT_CRITICAL(&mux);
        return model;
    }

    HcpHint driveHint() {
        portENTER_CRITICAL(&mux);
        const auto hint = liveHint(nowMs());
        portEXIT_CRITICAL(&mux);
        return hint;
    }

    bool statusFresh() { return driveHint() != HcpHint::Unknown; }

    void diagnostics(JsonObject out, bool includeSerial = false) {
        HcpSample frozen[HcpHistory::count];
        portENTER_CRITICAL(&mux);
        const HcpLink snapshot = link;
        const uint64_t now = nowMs();
        const bool busy = slot.pending != nullptr;
        const auto times = timing;
        const auto identityCopy = identity;
        const auto faultCopy = faults.complete;
        const auto faultState = faults.state();
        const auto faultCount = faults.received;
        const auto clockCopy = driveClock;
        const auto totals = statistics.complete;
        const auto totalsState = statistics.state();
        const bool totalsSupported = supportsStatistics();
        const bool supported = supportsDiagnostics();
        const bool canRead = !updateInProgress && canReadDiagnostics(now);
        const bool persisted = identity.serial[0] && strcmp(identity.serial, savedSerial) == 0;
        const bool manual = !readingDiagnostics() && !identity.wanted && !updateInProgress && canReadIdentity(now);
        const auto bits = flags;
        const bool hint = actuatorHint();
        const auto last = lastPause;
        const auto phase = pause;
        const auto losses = history.losses;
        const auto loss = history.lostAt;
        if (loss) memcpy(frozen, history.loss, sizeof(frozen));
        portEXIT_CRITICAL(&mux);
        out["profile"] = gateway ? "gateway" : "legacy";
        out["address"] = address;
        out["driveFirmware"] = String(identityCopy.version);
        out["expert"] = appConfig.hcpBus.expert;
        if (includeSerial) {
            const auto product = identityCopy.product();
            out["driveModel"] = product.model;
            out["driveArticleNumber"] = String(product.article);
            out["driveRevision"] = String(product.revision);
            out["driveSerial"] = String(identityCopy.serial);
            out["driveSerialSource"] = identityCopy.source();
            out["driveSerialStored"] = persisted;
        }
        JsonObject query = out["identity"].to<JsonObject>();
        query["phase"] = identityCopy.wanted == HcpIdentity::REQUEST_SERIAL ? "serial" :
                         identityCopy.wanted == HcpIdentity::REQUEST_FIRMWARE ? "firmware" : "done";
        query["canRefresh"] = includeSerial && manual;
        query["serialRequests"] = identityCopy.serialRequests;
        query["firmwareRequests"] = identityCopy.versionRequests;
        query["serialFrames"] = identityCopy.serialFrames;
        query["firmwareFrames"] = identityCopy.versionFrames;
        query["hasFirstPart"] = identityCopy.firstValid;
        query["rejected"] = identityCopy.rejected;
        query["lastReject"] = identityCopy.lastReject;
        auto trace = query["events"].to<JsonArray>();
        const uint32_t count = identityCopy.eventCount;
        const uint32_t retained = count < HcpIdentity::HISTORY ? count : HcpIdentity::HISTORY;
        for (uint32_t i = 0; i < retained; ++i) {
            const auto &ev = identityCopy.events[(count - retained + i) % HcpIdentity::HISTORY];
            auto entry = trace.add<JsonObject>();
            entry["ms"] = ev.ms;
            entry["sub"] = ev.sub;
            entry["counter"] = ev.counter;
            entry["length"] = ev.length;
            entry["result"] = ev.result;
        }
        if (snapshot.lastStatus) {
            out["driveFlags"] = bits;
            out["actuatorHint"] = hint;
        }
        // The flag is not an error code. Do not infer the current fault
        // from the newest historical record, even on a fresh connection.
        out["activeFaultCode"] = nullptr;
        if (includeSerial) {
            JsonObject stats = out["driveStatistics"].to<JsonObject>();
            if (totalsSupported) stats["autoRefreshMinutes"] = STATISTICS_INTERVAL_MS / 60000;
            stats["supported"] = totalsSupported;
            stats["canRead"] = totalsSupported && canRead;
            stats["phase"] = totalsState;
            if (totals.receivedAt) {
                stats["doorCycles"] = totals.doorCycles;
                stats["operatingHours"] = totals.operatingHours;
                stats["ageMs"] = now - totals.receivedAt;
            } else {
                stats["doorCycles"] = nullptr;
                stats["operatingHours"] = nullptr;
                stats["ageMs"] = nullptr;
            }
            JsonObject clockOut = out["driveClock"].to<JsonObject>();
            if (totalsSupported) clockOut["autoRefreshMinutes"] = CLOCK_INTERVAL_MS / 60000;
            clockOut["supported"] = supported;
            clockOut["canRead"] = canRead;
            clockOut["phase"] = clockCopy.state();
            char date[17];
            if (clockCopy.receivedAt && HcpCalendar::format(clockCopy.packed, date)) {
                clockOut["driveTime"] = String(date);
                clockOut["ageMs"] = now - clockCopy.receivedAt;
            } else {
                clockOut["driveTime"] = nullptr;
                clockOut["ageMs"] = nullptr;
            }
            JsonObject historyOut = out["faultHistory"].to<JsonObject>();
            if (totalsSupported) historyOut["autoRefreshMinutes"] = FAULTS_INTERVAL_MS / 60000;
            historyOut["supported"] = supported;
            historyOut["canRead"] = canRead;
            historyOut["phase"] = faultState;
            historyOut["received"] = faultCount;
            if (faultCopy.receivedAt) historyOut["ageMs"] = now - faultCopy.receivedAt;
            else historyOut["ageMs"] = nullptr;
            JsonArray records = historyOut["entries"].to<JsonArray>();
            if (faultCopy.receivedAt) {
                for (uint8_t slot = 0; slot < HcpFaults::SLOTS; ++slot) {
                    const auto &entry = faultCopy.rows[slot];
                    if (entry.empty()) continue;
                    JsonObject record = records.add<JsonObject>();
                    record["slot"] = slot;
                    record["code"] = entry.code;
                    record["detail"] = entry.detail;
                    char date[17];
                    if (entry.formatDate(date)) record["driveTime"] = String(date);
                    else record["driveTime"] = nullptr;
                }
            }
        }
        out["pauseEnabled"] = appConfig.hcpPause;
        out["lastPause"] = pauseName(last);
        out["pause"] = pauseName(phase);
        out["responseUs"] = times.lastUs;
        out["maxResponseUs"] = times.maxUs;
        out["over10ms"] = times.over10;
        out["over20ms"] = times.over20;
        out["over50ms"] = times.over50;
        out["droppedReplies"] = times.dropped;
        out["losses"] = losses;
        JsonArray rows = out["beforeLoss"].to<JsonArray>();
        if (loss) {
            for (const auto &bin : frozen) {
                if (bin.second > loss / 1000 || loss / 1000 - bin.second >= HcpHistory::count ||
                    bin.second < snapshot.startedAt / 1000) continue;
                JsonObject row = rows.add<JsonObject>();
                row["secondsBefore"] = loss / 1000 - bin.second;
                row["status"] = bin.status;
                row["polls"] = bin.polls;
                row["maxUs"] = bin.maxUs;
                row["crc"] = bin.crc;
                row["uart"] = bin.uart;
                row["invalid"] = bin.invalid;
                row["dropped"] = bin.dropped;
            }
        }
        // Keep heap allocation and serialization outside the critical section.
        out["state"] = snapshot.health(now);
        out["ready"] = snapshot.ready(now) && phase == HcpPause::Idle;
        out["statusFresh"] = snapshot.statusFresh(now);
        out["pending"] = busy;
        out["uptimeMs"] = now;
        auto age = [&](const char *key, uint64_t stamp) {
            if (stamp) out[key] = now - stamp;
            else out[key] = nullptr;
        };
        age("lastLossMs", loss);
        age("lastByteMs", snapshot.lastByte);
        age("lastFrameMs", snapshot.lastFrame);
        age("lastStatusMs", snapshot.lastStatus);
        age("lastPollMs", snapshot.lastPoll);
        age("lastScanMs", snapshot.lastScan);
        age("lastRecoveryMs", snapshot.lastRecovery);
        out["crcErrors"] = snapshot.crcErrors;
        out["malformedFrames"] = snapshot.malformed;
        out["uartErrors"] = times.uartErrors;
        out["recoveries"] = snapshot.recoveries;
        out["expiredCommands"] = snapshot.expired;
        out["rejectedCommands"] = snapshot.rejected;
    }

    /**
     * Write on 0x9D31+1 , byte1: target, byte2: current
     */
    uint16_t onDoorPositonChanged(uint16_t before, uint16_t val) {
        // on First Byte changed (current)
        if ((before & 0x00FF) != (val & 0x00FF)) {
            this->state->setCurrentPosition((float)(val & 0x00FF) / 200.0f);
            portENTER_CRITICAL(&mux);
            const float target = slot.target;
            portEXIT_CRITICAL(&mux);
            if (target > 0 && ((state->state == HoermannState::State::CLOSING && target >= state->currentPosition) ||
                               (state->state == HoermannState::State::OPENING && target <= state->currentPosition))) {
                stopDoor();
            }
        }
        // on Second Byte changed (target)
        if ((before & 0xFF00) != (val & 0xFF00)) {
            this->state->setTargetPosition((float)((val & 0xFF00) >> 8) / 200.0f);
        }

        return val;
    }
    
    /**
     * Write on 0x9D31+2 , byte1: current state
     */
    uint16_t onCurrentStateChanged(uint16_t before, uint16_t val) {
        // on First Byte changed
        if (((before & 0xFF00) != (val & 0xFF00))) {
            switch ((val & 0xFF00) >> 8) {
                case 0x1:
                    this->state->setState(HoermannState::State::OPENING);
                    break;
                case 0x2:
                    this->state->setState(HoermannState::State::CLOSING);
                    break;
                case 0x20:
                    this->state->setState(HoermannState::State::OPEN);
                    break;
                case 0x40:
                    this->state->setState(HoermannState::State::CLOSED);
                    break;
                case 0x80:
                    this->state->setState(HoermannState::State::HALFOPEN);
                    break;
                case 0x09:
                    this->state->setState(HoermannState::State::MOVE_VENTING);
                    break;
                case 0x05:
                    this->state->setState(HoermannState::State::MOVE_HALF);
                    break;
                case 0x0A:
                    this->state->setState(HoermannState::State::VENT);
                    break;
                case 0x00:
                    if (this->state->currentPosition == this->state->targetPosition && (int)(this->state->currentPosition * 200) == VENT_POS) {
                        this->state->setState(HoermannState::State::VENT);
                    } else {
                        this->state->setState(HoermannState::State::STOPPED);
                    }
                    break;
                default:
                    break;
            }
        }
        return val;
    }

    bool stopDoor() {
        if (state->state != HoermannState::State::OPENING && state->state != HoermannState::State::CLOSING)
            return statusFresh();
        return setCommand(&HoermannCommand::STARTSTOPDOOR);
    }
    bool closeDoor() { return setCommand(&HoermannCommand::STARTCLOSEDOOR); }
    bool openDoor() { return setCommand(&HoermannCommand::STARTOPENDOOR); }
    bool toggleDoor() { return state->currentPosition < 1 ? openDoor() : closeDoor(); }
    bool halfPositionDoor() { return setCommand(&HoermannCommand::STARTOPENDOORHALF); }
    bool ventilationPositionDoor() { return setCommand(&HoermannCommand::STARTVENTPOSITION); }
    bool turnLight(bool on) {
        return on == state->lightOn ? statusFresh() : toggleLight();
    }
    bool toggleLight() { return setCommand(&HoermannCommand::STARTTOGGLELAMP); }
    bool setPosition(int percent) {
        if (percent <= 5) return closeDoor();
        if (percent >= 95) return openDoor();
        const float target = percent / 100.0f;
        if (target == state->currentPosition) return statusFresh();
        return setCommand(state->currentPosition < target ? &HoermannCommand::STARTOPENDOOR :
                          &HoermannCommand::STARTCLOSEDOOR, target);
    }

   private:
    static uint64_t nowMs() { return esp_timer_get_time() / 1000; }

    void startPort() {
        if (!port.begin()) {
            portENTER_CRITICAL(&mux);
            ++timing.uartErrors;
            portEXIT_CRITICAL(&mux);
        }
    }

    bool setCommand(const HoermannCommand *command, float position = 0) {
        portENTER_CRITICAL(&mux);
        const bool accepted = enqueue(nowMs(), command, position,
                                           command == &HoermannCommand::STARTTOGGLELAMP);
        portEXIT_CRITICAL(&mux);
        if (!accepted) logger("Command rejected: HCP stale or busy", "HCP", LOG_WARNING);
        return accepted;
    }

    portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
    std::atomic<bool> stopRequested{false}, stopped{false};
    uint16_t position = 0, movement = 0xffff;
    char savedSerial[27] = {};
    uint32_t reportedEvents = 0;
    uint64_t nextCacheTry = 0;
    HcpPause lastPause = HcpPause::Idle;
    HcpHistory history;
    HcpTiming timing;
    HcpPort port;
};

HoermannGarageEngine *hoermannEngine = new HoermannGarageEngine();

void modbusServeTask(void *) {
    hoermannEngine->serve();
}

void plannedRestart(bool afterUpdate = false) {
    if (!afterUpdate && updateInProgress) return;
    hoermannEngine->preparePause();
    hoermannEngine->stopForRestart();
    ESP.restart();
}
