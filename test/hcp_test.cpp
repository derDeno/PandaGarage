// Host test: compile as C++11 or later. No Arduino SDK or connected drive needed.
#include <assert.h>
#include <string.h>
#include "../src/hcp_protocol.h"
#include "../src/hcp_history.h"
#include "../src/hcp_settings.h"
#include "../src/hcp_frame.h"

#include <stdio.h>

// Optional arguments: raw RTU captures of legacy polls with idle replies.
static void replay(const char *path) {
    struct Command {
        uint16_t commandRegPlus2Value, commandEndPlus2Value, commandRegPlus3Value, commandEndPlus3Value;
    };
    HcpSession<Command> device;
    device.identity.wanted = 0;
    FILE *f = fopen(path, "rb");
    assert(f);
    uint8_t bytes[70000];
    const size_t n = fread(bytes, 1, sizeof(bytes), f);
    assert(feof(f));
    fclose(f);
    unsigned status = 0, polls = 0, matched = 0;
    for (size_t i = 0; i + 17 <= n;) {
        const auto *p = bytes + i;
        size_t length = p[0] == 0 && p[1] == 16 ? 27 : p[0] == 2 && p[1] == 23 ? 17 : 0;
        if (!length || i + length > n ||
            HcpFrame::classify(p, length, 2) != HcpFrame::Result::Request) {
            ++i;
            continue;
        }
        i += length;
        if (length == 27) {
            device.onStatus(p, i);
            ++status;
        } else {
            HcpReply out;
            device.reply(p, i, out);
            ++polls;
            if (i + out.size <= n && bytes[i] == 2 && bytes[i + 1] == 23) {
                assert(!memcmp(out.bytes, bytes + i, out.size));
                i += out.size;
                ++matched;
            }
        }
    }
    printf("%s: %u broadcasts, %u requests, %u exact replies\n", path, status, polls, matched);
    assert(matched && polls == matched);
}

static void testBusSettings() {
    HcpBusSettings bus;
    bus.load(0xff, false, 2);
    assert(!bus.expert && !bus.gateway && bus.address == 2);
    assert(bus.apply("gateway", nullptr, nullptr) && bus.gateway && bus.address == 42);
    assert(!bus.apply("legacy", "42", "false") && bus.gateway && bus.address == 42);
    assert(!bus.apply(nullptr, "2", nullptr));
    assert(!bus.apply("other", nullptr, "true"));
    assert(!bus.apply(nullptr, "42x", "true"));
    assert(!bus.apply(nullptr, nullptr, "on"));
    assert(bus.apply(nullptr, "2", "true") && bus.expert && bus.gateway && bus.address == 2);
    assert(bus.apply(nullptr, nullptr, "false") && bus.address == 42);
    assert(bus.apply("legacy", nullptr, nullptr) && bus.address == 2);
    for (unsigned i = 0; i < 4; ++i) {
        const bool gateway = i & 1;
        const uint8_t address = i & 2 ? 42 : 2;
        bus.load(0xff, gateway, address);
        assert(bus.gateway == gateway && bus.address == address);
        assert(bus.expert == (address != bus.preset()));
        HcpBusSettings after;
        after.load(bus.packed(), !gateway, 0);
        assert(after.packed() == bus.packed());
        assert(after.apply(nullptr, nullptr, "true"));
        assert(after.apply(gateway ? "legacy" : "gateway", nullptr, nullptr));
        assert(after.address == address && after.gateway != gateway && after.expert);
        bus.load(after.packed(), gateway, 2);
        assert(bus.packed() == after.packed());
    }
}

static void testDriveModel() {
    HcpIdentity id;
    auto expect = [&](const char *name, const char *article, const char *revision) {
        const auto product = id.product();
        assert(!strcmp(product.model, name));
        assert(!strcmp(product.article, article));
        assert(!strcmp(product.revision, revision));
    };
    expect("", "", "");
    assert(id.restore("00001234567890124510320B12"));
    expect("Hörmann SupraMatic P4", "4510320", "B12");
    assert(!id.confirmedModel()[0]); // never publish the cached P4
    assert(!id.live && id.request(100) == 5);

    // Keep the cached model until the complete serial arrives.
    const auto *first = reinterpret_cast<const uint8_t *>("00001234567890");
    const auto *last = reinterpret_cast<const uint8_t *>("124510307B6");
    id.transfer(0x81, 12, first, 14, 167);
    expect("Hörmann SupraMatic P4", "4510320", "B12");
    assert(!id.confirmedModel()[0]);
    id.transfer(2, 12, last, 12, 234);
    assert(!strcmp(id.confirmedModel(), "Hörmann SupraMatic E4"));
    assert(id.live && !strcmp(id.source(), "live"));
    expect("Hörmann SupraMatic E4", "4510307", "B6");
    id.restart();
    assert(!id.live && !strcmp(id.source(), "cached"));
    assert(!id.confirmedModel()[0]);
    expect("Hörmann SupraMatic E4", "4510307", "B6");

    assert(id.restore("00001234567890120001234B6"));
    expect("", "0001234", "B6");
    id.live = true;
    assert(!id.confirmedModel()[0]);
    assert(id.restore("00001234567890124510307B"));
    expect("", "", "");
    assert(id.restore("4510307B6X"));
    expect("", "", "");
    assert(id.restore("4510307X45103B6"));
    expect("", "", "B6");
    assert(id.restore("TESTB6"));
    expect("", "", "B6");
    assert(id.restore("00001234567890124510320b08"));
    expect("Hörmann SupraMatic P4", "4510320", "b08");
}

static void testDrivePadding() {
    // Synthetic identity, real transfer sizes and counter sequence of the E4.
    const auto *a = reinterpret_cast<const uint8_t *>("00001234567890");
    const auto *expected = "00001234567890123456789B6";
    uint8_t b[12] = {'1','2','3','4','5','6','7','8','9','B','6',0};
    for (unsigned pad = 0; pad <= 255; ++pad) {
        b[11] = uint8_t(pad);
        HcpIdentity id;
        assert(id.request(4698) == 5);
        id.transfer(229, 12, a, 14, 4766);
        id.transfer(102, 12, b, 12, 4832);
        assert(id.live && !id.rejected && id.wanted == 6);
        if (pad <= 0x20 || pad >= 0x7f) {
            assert(!strcmp(id.serial, expected));
        } else {
            assert(strlen(id.serial) == 26 && uint8_t(id.serial[25]) == pad);
        }
    }

    HcpIdentity cached;
    assert(cached.restore(expected) && cached.request(10) == 5);
    cached.transfer(0x82, 12, a, 14, 15);
    b[5] = 0x1f;  // truncated prefix of the previously validated drive serial
    cached.transfer(3, 12, b, 12, 20);
    assert(!cached.live && !strcmp(cached.serial, expected) && cached.firstValid);
    b[5] = '6';
    cached.transfer(3, 12, b, 12, 21);
    assert(cached.live && !strcmp(cached.serial, expected));
    assert(cached.request(23) == 6);
    const uint8_t fw[12] = {'F','W',' ','4',' ',' ',0xff,0,0x7f,0,'X','Y'};
    cached.transfer(4, 13, fw, 12, 24);
    assert(!strcmp(cached.version, "FW 4") && !cached.wanted);

    HcpIdentity single;
    assert(single.request(9) == 5);
    const uint8_t one[12] = {'1','2','3','4','5','6','7','8','9','B','1',0xff};
    single.transfer(0, 12, one, 12, 10);
    assert(single.live && !strcmp(single.serial, "123456789B1"));
    HcpIdentity split;
    uint8_t shortId[14] = {'0','1','2','3','4','5','6','7','8','9','0','B','1',0xff};
    uint8_t padding[12];
    memset(padding, 0xff, sizeof(padding));
    assert(split.request(10) == 5);
    split.transfer(0x82, 12, shortId, 14, 11);
    split.transfer(3, 12, padding, 12, 12);
    assert(split.live && !strcmp(split.serial, "01234567890B1"));
    HcpIdentity empty;
    assert(empty.request(10) == 5);
    uint8_t invalid[12] = {};
    invalid[0] = 0xff;
    empty.transfer(0, 12, invalid, 12, 11);
    assert(!empty.live && !empty.serial[0] && empty.rejected == 1);
}

static void testIdentity() {
    const auto *sn = reinterpret_cast<const uint8_t *>("123456789012345678901234B6");
    const auto *fw = reinterpret_cast<const uint8_t *>("002535-00.ab");
    const uint8_t blank[14] = {};
    HcpIdentity id;
    assert(!id.restore("") && !id.restore("    ") && !id.restore("A\nB"));
    assert(!id.restore("123456789012345678901234567"));
    assert(!strcmp(id.source(), "unavailable"));
    assert(id.request(3000) == 5);
    id.transfer(0x82, 12, sn, 14, 3100);
    id.transfer(0x82, 12, sn, 8, 3200);
    id.transfer(0x82, 12, blank, 14, 3300);
    assert(id.firstValid && id.rejected == 2 && !id.live);
    assert(!id.request(33000) && id.request(33100) == 5);
    id.transfer(3, 12, sn + 14, 12, 33200);
    assert(!strcmp(id.serial, (const char *)sn) && !strcmp(id.source(), "live"));
    assert(id.serialRequests == 2 && id.serialFrames == 4 && id.wanted == 6);
    assert(id.request(33201) == 6);
    id.transfer(4, 13, fw, 12, 33202);
    assert(id.versionFrames == 1 && !id.wanted);
    HcpIdentity reboot;
    assert(reboot.restore(id.serial) && !strcmp(reboot.source(), "cached"));
    assert(reboot.request(1) == 5);
    reboot.transfer(1, 12, sn + 14, 12, 5);
    assert(!strcmp(reboot.lastReject, "missing_first") && !reboot.live);
    reboot.transfer(128, 12, sn, 14, 6);
    reboot.interrupted();
    assert(reboot.request(30006) == 5);
    reboot.transfer(2, 12, sn + 14, 12, 30007);
    assert(!reboot.live && !strcmp(reboot.lastReject, "missing_first"));
    assert(reboot.request(60006) == 5 && reboot.request(90006) == 6);
    assert(!strcmp(reboot.serial, (const char *)sn) && !strcmp(reboot.source(), "cached"));
    reboot.transfer(3, 13, fw, 12, 90007);
    assert(!reboot.wanted && !strcmp(reboot.version, (const char *)fw));
    reboot.restart();
    assert(!reboot.version[0] && !reboot.serialRequests && !reboot.rejected);
    assert(reboot.request(91000) == 5);
    reboot.transfer(128, 12, sn, 14, 91002);
    reboot.transfer(3, 12, blank, 12, 91004);
    assert(!reboot.live && !strcmp(reboot.lastReject, "invalid_text"));
    reboot.transfer(3, 12, sn + 14, 12, 91005);
    assert(reboot.live && !strcmp(reboot.serial, (const char *)sn));
    HcpIdentity single;
    assert(single.request(2) == 5);
    single.transfer(0, 12, (const uint8_t *)"ABC123      ", 12, 4);
    assert(!strcmp(single.serial, "ABC123") && single.live);
    for (unsigned i = 0; i < 20; ++i) single.transfer(0, 12, sn, 12, 5 + i);
    assert(single.eventCount == 22 && single.rejected == 20 && !strcmp(single.serial, "ABC123"));
    assert(single.events[21 % HcpIdentity::HISTORY].ms == 24);
}

static void testPeriodicDiagnostics() {
    struct Command {
        uint16_t commandRegPlus2Value, commandEndPlus2Value, commandRegPlus3Value, commandEndPlus3Value;
    };
    using Session = HcpSession<Command>;
    Session s;
    static_assert(Session::STATISTICS_INTERVAL_MS == 300000, "counters every 5 minutes");
    static_assert(Session::CLOCK_INTERVAL_MS == 1800000, "clock every 30 minutes");
    static_assert(Session::FAULTS_INTERVAL_MS == 3600000, "history every 60 minutes");
    const uint64_t start = uint64_t(UINT32_MAX) - 60000;
    uint8_t status[27] = {};
    status[11] = 0x40;
    s.readySince = start - 3000;
    s.onStatus(status, start - 3000);
    s.identity.wanted = 0;
    strcpy(s.identity.serial, "TEST4510307B6");
    strcpy(s.identity.version, "002535-00.ab");
    auto schedule = [&](uint64_t now) {
        s.link.lastPoll = now - 60;
        s.onStatus(status, now);
        s.tick(now);
        s.scheduleDiagnostics(now);
    };
    schedule(start);
    assert(!s.readingDiagnostics()); // cached serial
    s.identity.live = true;
    s.gateway = true;
    schedule(start);
    assert(!s.readingDiagnostics());
    s.gateway = false;
    strcpy(s.identity.serial, "TEST4510320B6");
    schedule(start);
    assert(!s.readingDiagnostics() && s.canReadDiagnostics(start));
    strcpy(s.identity.serial, "TEST4510307B6");
    const auto ready = s;

    uint8_t poll[17] = {2,0x17,0x9c,0xb9,0,8,0x9c,0x41,0,2,4,0,3};
    uint8_t data[29] = {2,0x17,0x9c,0xb9,0,2,0x9c,0x41,0,4,8,0,4};
    auto exchange = [&](uint64_t now, unsigned selector, uint8_t sub, uint8_t index) {
        s.onStatus(status, now);
        s.tick(now);
        HcpReply request, reply;
        s.reply(poll, now, request);
        assert(request.bytes[6] == 0x22);
        assert((request.bytes[7] * 256u + request.bytes[8]) == selector);
        data[9] = sub == 3 ? 8 : 4;
        data[10] = 2 * data[9];
        data[11] = ++poll[11];
        data[13] = sub;
        data[14] = index;
        data[15] = sub == 3 ? 7 : 0x80;
        data[16] = 0x80;
        data[17] = 0xac;
        data[18] = 1;
        s.tick(now + 62);
        s.reply(data, now + 62, reply);
        ++poll[11];
    };
    // Two hours including simultaneous deadlines and a 32-bit uptime rollover.
    for (unsigned round = 0; round <= 24; ++round) {
        const uint64_t now = start + round * Session::STATISTICS_INTERVAL_MS;
        schedule(now);
        assert(s.statistics.reading() && !s.driveClock.reading() && !s.faults.reading());
        exchange(now, 0x1103, 9, 3);
        exchange(now + 130, 0x1109, 9, 9);
        schedule(now + 4999);
        assert(!s.readingDiagnostics());
        schedule(now + 5000);
        if (round % 6 == 0) {
            assert(s.driveClock.reading());
            exchange(now + 5000, 0x0800, 0x0b, 8);
            assert(s.driveClock.receivedAt == now + 5062);
        } else assert(!s.readingDiagnostics());
        schedule(now + 9999);
        assert(!s.readingDiagnostics());
        schedule(now + 10000);
        if (round % 12 == 0) {
            assert(s.faults.reading());
            for (unsigned i = 0; i < 10; ++i)
                exchange(now + 10000 + 130 * i, 0x0100 + i, 3, i);
            assert(s.faults.complete.receivedAt == now + 11232);
        } else assert(!s.readingDiagnostics());
        if (round < 24) {
            schedule(now + Session::STATISTICS_INTERVAL_MS - 1);
            assert(!s.readingDiagnostics());
        }
    }

    // All three manual controls work immediately after a complete automatic
    // round, even within the five-second stagger. They remain mutually exclusive.
    const uint64_t manual = start + 2 * Session::FAULTS_INTERVAL_MS + 12000;
    schedule(manual);
    assert(s.refreshFaults(manual));
    assert(!s.refreshStatistics(manual) && !s.refreshClock(manual));
    for (unsigned i = 0; i < 10; ++i)
        exchange(manual + 130 * i, 0x0100 + i, 3, i);
    assert(s.refreshClock(manual + 1300));
    exchange(manual + 1300, 0x0800, 0x0b, 8);
    assert(s.refreshStatistics(manual + 1430));
    exchange(manual + 1430, 0x1103, 9, 3);
    exchange(manual + 1560, 0x1109, 9, 9);
    schedule(manual + 1430 + Session::STATISTICS_INTERVAL_MS - 1);
    assert(!s.readingDiagnostics());
    schedule(manual + 1430 + Session::STATISTICS_INTERVAL_MS);
    assert(s.statistics.reading());

    // Neither failed reads nor a complete list from the app trigger retries.
    s = ready;
    schedule(start);
    s.tick(start + 400);
    schedule(start + 5000);
    assert(s.driveClock.reading());
    s.tick(start + 5400);
    schedule(start + 10000);
    assert(s.faults.reading());
    s.tick(start + 10400);
    schedule(start + 20000);
    assert(!s.readingDiagnostics());
    assert(s.refreshClock(start + 20000)); // manual refresh is still available
    exchange(start + 20000, 0x0800, 0x0b, 8);
    data[9] = 8;
    data[10] = 16;
    data[13] = 3;
    for (int i = 9; i >= 0; --i) {
        data[14] = i;
        s.faults.observe(data, start + 30000 + (9 - i) * 130);
    }
    assert(s.faults.lastRefresh == start + 31170);
    for (unsigned halfHour = 1; halfHour <= 2; ++halfHour) {
        const uint64_t next = start + halfHour * Session::CLOCK_INTERVAL_MS;
        schedule(next);
        assert(s.statistics.reading());
        s.interruptDiagnostics();
        schedule(next + 19999);
        assert(!s.readingDiagnostics());
        schedule(next + 20000);
        assert(s.driveClock.reading());
        s.interruptDiagnostics();
    }
    schedule(start + Session::FAULTS_INTERVAL_MS + 31169);
    assert(!s.readingDiagnostics());
    schedule(start + Session::FAULTS_INTERVAL_MS + 31170);
    assert(s.faults.reading());

    s = ready;
    s.prepare(start, true);
    schedule(start + 5000);
    assert(!s.readingDiagnostics());
    s = ready;
    Command cmd = {};
    assert(s.enqueue(start, &cmd, 0, true));
    schedule(start + 10);
    assert(!s.readingDiagnostics());
    s = ready;
    status[11] = 0x20;
    schedule(start);
    assert(!s.readingDiagnostics());
    status[11] = 0x40;
    schedule(start + 10000);
    schedule(start + 12999);
    assert(!s.readingDiagnostics());
    schedule(start + 13000);
    assert(s.statistics.reading());
}

static void testDriveStatistics() {
    struct Command {
        uint16_t commandRegPlus2Value, commandEndPlus2Value, commandRegPlus3Value, commandEndPlus3Value;
    };
    HcpSession<Command> s;
    uint8_t status[27] = {};
    status[11] = 0x40;
    s.readySince = 1;
    s.onStatus(status, 1);
    s.onStatus(status, 3990);
    s.link.lastPoll = 3900;
    s.identity.wanted = 0;
    strcpy(s.identity.serial, "TEST4510307B6");
    strcpy(s.identity.version, "002535-00.ab");
    assert(!s.refreshStatistics(4000));
    s.identity.live = true;
    s.gateway = true;
    assert(!s.refreshStatistics(4000));
    s.gateway = false;
    s.address = 3;
    assert(!s.refreshStatistics(4000));
    s.address = 2;
    strcpy(s.identity.serial, "TEST4510320B6");
    assert(!s.refreshStatistics(4000));
    strcpy(s.identity.serial, "TEST4510307B6");
    assert(!s.refreshStatistics(4189)); // stale poll

    uint8_t poll[17] = {2,0x17,0x9c,0xb9,0,8,0x9c,0x41,0,2,4,0x7b,3};
    // Recorded 1103 and 1109 transfers, with their original poll counters and CRCs.
    uint8_t cycles[] = {2,0x17,0x9c,0xb9,0,2,0x9c,0x41,0,4,8,0x7c,
                        4,9,3,0x52,0x1e,0,0,0x8d,0xc0};
    uint8_t hours[] = {2,0x17,0x9c,0xb9,0,2,0x9c,0x41,0,4,8,0x74,
                       4,9,9,0x47,0x35,0,0,0x60,0x63};
    assert(HcpFrame::classify(cycles, sizeof(cycles), 2) == HcpFrame::Result::Request);
    assert(HcpFrame::classify(hours, sizeof(hours), 2) == HcpFrame::Result::Request);
    auto exchange = [&](uint8_t *p, unsigned now) {
        HcpReply out;
        s.onStatus(status, now - 1);
        s.tick(now);
        s.reply(p, now, out);
        assert(!HcpFrame::checksum(out.bytes, out.size));
        return out;
    };
    auto request = [&](unsigned now, uint8_t counter, uint8_t index) {
        poll[11] = counter;
        const auto out = exchange(poll, now);
        assert(out.bytes[6] == 0x22 && out.bytes[7] == 0x11 && out.bytes[8] == index);
        for (int i = 9; i < 19; ++i) assert(!out.bytes[i]);
    };
    auto &stats = s.statistics;
    assert(s.refreshStatistics(4000));
    assert(!s.refreshStatistics(4000) && !s.refreshClock(4000) &&
           !s.refreshFaults(4000) && !s.refreshIdentity(4000));
    request(4010, 0x7b, 3);
    exchange(cycles, 4071);
    assert(!stats.complete.receivedAt && stats.reading());
    request(4140, 0x73, 9);
    exchange(hours, 4202);
    assert(stats.complete.doorCycles == 7762 && stats.complete.operatingHours == 13639);
    assert(!strcmp(stats.state(), "done") && stats.complete.receivedAt == 4202);

    const auto good = s;
    for (int i = 0; i < 11; ++i) {
        s = good;
        assert(s.refreshStatistics(4210));
        request(4220, 0x7b, 3);
        cycles[15] = 0x53;
        exchange(cycles, 4281);
        assert(stats.complete.doorCycles == 7762);
        request(4350, 0x73, 9);
        uint8_t bad[sizeof(hours)];
        memcpy(bad, hours, sizeof(hours));
        Command cmd = {};
        switch (i) {
            case 0: ++bad[11]; break;
            case 1: bad[14] = 5; break;
            case 2: bad[13] = 0x0b; break;
            case 3: bad[9] = 3; break;
            case 4: memset(bad + 15, 0xff, 4); break;
            case 5: s.tick(4750); break;
            case 6: s.prepare(4360, true); break;
            case 7: assert(s.enqueue(4360, &cmd, 0, true)); break;
            case 8: status[11] = 1; s.onStatus(status, 4360); status[11] = 0x40; break;
            case 9: assert(exchange(poll, 4415).bytes[6] == 1); break;
            case 10: s.interruptDiagnostics(); break;
        }
        if (i < 5) exchange(bad, 4412);
        assert(!strcmp(stats.state(), "failed"));
        assert(stats.complete.receivedAt == 4202 && stats.complete.doorCycles == 7762 &&
               stats.complete.operatingHours == 13639);
    }
    s = good;
    status[11] = 1;
    s.onStatus(status, 4250);
    assert(!s.refreshStatistics(4251));
    status[11] = 0x40;
    s.onStatus(status, 6000);
    s.onStatus(status, 8990);
    s.link.lastPoll = 8950;
    s.scheduleDiagnostics(8999);
    assert(!s.readingDiagnostics());
    s.scheduleDiagnostics(9000);
    assert(stats.reading());
    request(9010, 127, 3);
    cycles[11] = 0;
    memset(cycles + 15, 0, 4);
    exchange(cycles, 9071);
    request(9140, 0x73, 9);
    hours[17] = 1;
    exchange(hours, 9202);
    assert(stats.complete.doorCycles == 0 && stats.complete.operatingHours == 79175);
    assert(s.refreshIdentity(9210) && !stats.complete.receivedAt);
}

static void testDriveClock() {
    struct Command {
        uint16_t commandRegPlus2Value, commandEndPlus2Value, commandRegPlus3Value, commandEndPlus3Value;
    };
    HcpSession<Command> s;
    uint8_t status[27] = {};
    status[11] = 0x40;
    s.readySince = 1;
    s.onStatus(status, 1);
    s.onStatus(status, 3990);
    s.link.lastPoll = 3900;
    s.identity.wanted = 0;
    strcpy(s.identity.serial, "TESTB6");
    strcpy(s.identity.version, "002535-00.ab");
    assert(!s.refreshClock(4000)); // cached
    s.identity.live = true;
    s.gateway = true;
    assert(!s.refreshClock(4000));
    s.gateway = false;
    uint8_t poll[17] = {2,0x17,0x9c,0xb9,0,8,0x9c,0x41,0,2,4,0x0f,3};
    // Recorded on 2026-12-16. The drive reported 00:04 in its own time.
    uint8_t stamp[] = {2,0x17,0x9c,0xb9,0,2,0x9c,0x41,0,4,8,0x10,
                       4,0x0b,8,0x80,0x80,0xac,1,0xcb,0xc8};
    assert(HcpFrame::classify(stamp, sizeof(stamp), 2) == HcpFrame::Result::Request);
    auto exchange = [&](uint8_t *p, unsigned now) {
        HcpReply out;
        s.tick(now);
        s.reply(p, now, out);
        assert(!HcpFrame::checksum(out.bytes, out.size));
        return out;
    };
    assert(exchange(poll, 4000).bytes[6] == 1); // no automatic request
    exchange(stamp, 4010);
    assert(!s.driveClock.receivedAt && !strcmp(s.driveClock.state(), "idle"));
    assert(s.refreshClock(4020));
    assert(!s.refreshIdentity(4020) && !s.refreshClock(4020) && !s.refreshFaults(4020));
    auto out = exchange(poll, 4030);
    assert(out.bytes[6] == 0x22 && out.bytes[7] == 8 && !out.bytes[8]);
    exchange(stamp, 4092);
    char text[17];
    assert(s.driveClock.receivedAt == 4092 && !strcmp(s.driveClock.state(), "done"));
    assert(HcpCalendar::format(s.driveClock.packed, text));
    assert(!strcmp(text, "2026-12-16T00:04"));
    const auto good = s;
    for (int test = 0; test < 11; ++test) {
        s = good;
        s.onStatus(status, 4100);
        assert(s.refreshClock(4100));
        uint8_t bad[sizeof(stamp)];
        memcpy(bad, stamp, sizeof(stamp));
        Command cmd = {};
        if (test == 0) {
            poll[13] = 1;
            assert(exchange(poll, 4110).bytes[6] == 1);
            poll[13] = 0;
        } else {
            assert(exchange(poll, 4110).bytes[6] == 0x22);
            switch (test) {
                case 1: ++bad[11]; break;
                case 2: ++bad[14]; break;
                case 3: bad[9] = 3; break;
                case 4: bad[15] = 0xff; break;
                case 5: s.tick(4500); break;
                case 6: s.prepare(4120, true); break;
                case 7: assert(s.enqueue(4120, &cmd, 0, true)); break;
                case 8: status[11] = 1; s.onStatus(status, 4120); status[11] = 0x40; break;
                case 9: assert(exchange(poll, 4120).bytes[6] == 1); break;
                case 10: s.interruptDiagnostics(); break;
            }
            if (test < 5) exchange(bad, 4172);
        }
        assert(!strcmp(s.driveClock.state(), "failed"));
        assert(s.driveClock.receivedAt == good.driveClock.receivedAt &&
               s.driveClock.packed == good.driveClock.packed);
    }
    s = good;
    assert(s.refreshFaults(4100) && !s.refreshClock(4100));
    s = good;
    assert(s.refreshClock(4100));
    poll[11] = 0x7f;
    stamp[11] = 0;
    exchange(poll, 4110);
    exchange(stamp, 4172);
    assert(s.driveClock.receivedAt == 4172);
}

static void testManualFaultRead() {
    struct Command {
        uint16_t commandRegPlus2Value, commandEndPlus2Value, commandRegPlus3Value, commandEndPlus3Value;
    };
    HcpSession<Command> s;
    uint8_t status[27] = {};
    uint8_t poll[17] = {2,0x17,0x9c,0xb9,0,8,0x9c,0x41,0,2,4,0x7f,3};
    uint8_t fault[29] = {2,0x17,0x9c,0xb9,0,2,0x9c,0x41,0,8,16,0,4,3,0,
                          7,2,0x48,0,0xc1,6,0,0,0x20,0x7f,0xac,1};
    status[11] = 0x40;
    s.readySince = 1;
    s.onStatus(status, 1);
    s.link.lastPoll = 3900;
    s.onStatus(status, 3990);
    s.identity.wanted = 0;
    strcpy(s.identity.serial, "TESTB6");
    strcpy(s.identity.version, "002535-00.ab");
    assert(!s.refreshFaults(4000)); // cached only
    s.identity.live = true;
    s.gateway = true;
    assert(!s.refreshFaults(4000));
    s.gateway = false;
    s.address = 3;
    assert(!s.refreshFaults(4000));
    s.address = 2;
    auto exchange = [&](uint8_t *p, unsigned now) {
        const unsigned n = 11 + p[10];
        const auto crc = HcpFrame::checksum(p, n);
        p[n] = crc;
        p[n + 1] = crc >> 8;
        assert(HcpFrame::classify(p, n + 2, 2) == HcpFrame::Result::Request);
        HcpReply out;
        s.tick(now);
        s.reply(p, now, out);
        assert(!HcpFrame::checksum(out.bytes, out.size));
        return out;
    };
    assert(s.refreshFaults(4000));
    assert(!s.refreshFaults(4000) && !s.refreshIdentity(4000));
    // Recorded app slots in request order. Simulate the individual responses.
    const uint32_t times[] = {0x1ac7f20,0x1ac7be0,0x1ac7b40,0x1ac7880,0x1310c62,
                              0x1310a80,0x13135f6,0x1314320,0x1313f76,0x1a9d575};
    for (unsigned i = 0; i < 10; ++i) {
        const unsigned now = 4001 + i * 130;
        s.onStatus(status, now);
        auto out = exchange(poll, now);
        assert(out.bytes[6] == 0x22 && out.bytes[7] == 1 && out.bytes[8] == i);
        for (int j = 9; j < 19; ++j) assert(!out.bytes[j]);
        assert(!s.faults.complete.receivedAt && s.faults.received == i);
        fault[11] = poll[11] + 1;
        fault[14] = i;
        fault[15] = i == 7 ? 5 : i == 6 || i == 8 ? 4 : 7;
        fault[16] = fault[15] == 7 ? 2 : fault[15] == 4 ? 1 : 0;
        for (unsigned j = 0; j < 4; ++j) fault[23 + j] = times[i] >> (8 * j);
        out = exchange(fault, now + 68);
        assert(out.bytes[4] == 4 && !out.bytes[6]); // no experimental ACK
        poll[11] += 2;
    }
    const auto &snapshot = s.faults.complete;
    assert(snapshot.receivedAt == 5239 && s.faults.received == 10);
    for (unsigned i = 0; i < 10; ++i) assert(snapshot.rows[i].packed == times[i]);
    assert(!strcmp(s.faults.state(), "done"));
    s.onStatus(status, 5300);
    assert(exchange(poll, 5301).bytes[6] == 1);
    auto baseline = s;
    for (unsigned failure = 0; failure < 9; ++failure) {
        s = baseline;
        assert(s.refreshFaults(5302));
        assert(exchange(poll, 5303).bytes[6] == 0x22);
        fault[11] = poll[11] + 1;
        fault[14] = 0;
        Command cmd = {};
        switch (failure) {
            case 0: // ordinary intervening polls must never retry the request
                for (unsigned t = 5400; t <= 5800; t += 100) {
                    s.onStatus(status, t);
                    assert(exchange(poll, t).bytes[6] == 1);
                }
                break;
            case 1: fault[14] = 1; exchange(fault, 5370); break;
            case 2: ++fault[11]; exchange(fault, 5370); break;
            case 3: s.prepare(5320, true); break;
            case 4: status[11] = 1; s.onStatus(status, 5320); status[11] = 0x40; break;
            case 5: assert(s.enqueue(5320, &cmd, 0, false)); break;
            case 6: s.tick(6100); break;
            case 7: poll[13] = 1; exchange(poll, 5350); poll[13] = 0; break;
            case 8: exchange(fault, 5370); exchange(fault, 5420); break;
        }
        assert(!strcmp(s.faults.state(), "failed"));
        assert(snapshot.receivedAt == 5239 && snapshot.rows[0].packed == times[0]);
    }
}

static void testLatestStoredFault() {
    HcpFaults::Snapshot list;
    assert(list.latest().empty());
    char date[17];
    list.rows[8] = {0, 0xfe, 2};
    assert(list.latest().code == 0xfe && !list.latest().formatDate(date));
    list.rows[0] = {0x01ac7f20, 7, 2};  // 00:57
    list.rows[9] = {0x01a9d575, 7, 2};  // September
    assert(list.latest().formatDate(date) && !strcmp(date, "2026-12-15T00:57"));
    // The raw packed number for 01:00 is smaller than the one for 00:57.
    list.rows[6] = {0x01ac7801, 4, 1};
    assert(list.latest().code == 4 && list.latest().formatDate(date));
    assert(!strcmp(date, "2026-12-15T01:00"));
    list.rows[2] = {0x01ac7801, 3, 0};
    assert(list.latest().code == 3);
    list.rows[7] = {0x01ac8000, 5, 0};  // next day
    assert(list.latest().code == 5 && list.latest().formatDate(date));
    assert(!strcmp(date, "2026-12-16T00:00"));
}

static void testDriveFaults() {
    struct Command {
        uint16_t commandRegPlus2Value, commandEndPlus2Value, commandRegPlus3Value, commandEndPlus3Value;
    };
    HcpSession<Command> s;
    // Recorded B6 transfers, slots 9 to 0. Only the changing counter and
    // RTU CRC are generated here. The drive reports local minute values.
    const uint8_t rows[][6] = {
        {3,0,0x4a,0x1b,0x31,1}, {7,2,0x75,0xd5,0xa9,1},
        {4,1,0x76,0x3f,0x31,1}, {5,0,0x20,0x43,0x31,1},
        {4,1,0xf6,0x35,0x31,1}, {7,2,0x80,0x0a,0x31,1},
        {7,2,0x62,0x0c,0x31,1}, {7,2,0x80,0x78,0xac,1},
        {7,2,0x40,0x7b,0xac,1}, {7,2,0xe0,0x7b,0xac,1}
    };
    uint8_t p[29] = {2,0x17,0x9c,0xb9,0,2,0x9c,0x41,0,8,16,1,4,3,9,0,0,0x48,0,0xc1,6};
    auto transfer = [&](unsigned index, uint64_t now) {
        p[11] = 1 + index * 2;
        p[14] = 9 - index;
        memcpy(p + 15, rows[index], 2);
        memcpy(p + 23, rows[index] + 2, 4);
        auto crc = HcpFrame::checksum(p, 27);
        p[27] = crc;
        p[28] = crc >> 8;
        assert(HcpFrame::classify(p, sizeof(p), 2) == HcpFrame::Result::Request);
        HcpReply out;
        s.reply(p, now, out);
        assert(out.size == 9 && HcpFrame::checksum(out.bytes, out.size) == 0);
        assert(out.bytes[3] == p[11] && out.bytes[5] == 4);
        assert(out.bytes[4] == (s.gateway ? 0 : 4));
        assert(out.bytes[6] == (s.gateway ? 0xfe : 0));
        assert(!s.slot.pending && !out.confirms);
    };
    // A standalone 0100 response is not a full list, even if it is newer.
    uint8_t single[] = {2,0x17,0x9c,0xb9,0,2,0x9c,0x41,0,8,16,0x53,4,3,0,
                        7,2,0x48,0,0xc1,6,0,0,0x20,0x7f,0xac,1,0x1a,0x62};
    assert(HcpFrame::classify(single, sizeof(single), 2) == HcpFrame::Result::Request);
    HcpReply out;
    s.reply(single, 67, out);
    assert(!s.faults.complete.receivedAt && !s.slot.pending && !out.confirms);
    for (unsigned i = 0; i < 10; ++i) transfer(i, 100 + i * 130);
    auto &list = s.faults.complete;
    assert(list.receivedAt == 1270 && list.rows[0].packed == 0x01ac7be0);
    assert(list.rows[0].code == 7 && list.rows[0].detail == 2 && list.rows[9].code == 3);
    for (auto &row : list.rows) assert(row.validDate());
    s.reply(single, 1500, out);
    assert(list.receivedAt == 1270 && list.rows[0].packed == 0x01ac7be0);
    s.gateway = true;
    for (unsigned i = 0; i < 10; ++i) if (i != 5) transfer(i, 2000 + i * 130);
    assert(list.receivedAt == 1270);
    transfer(0, 4000);
    for (unsigned i = 1; i < 10; ++i) transfer(i, 6000 + i * 130);
    assert(list.receivedAt == 1270);
    for (unsigned i = 0; i < 10; ++i) {
        if (i == 4) s.tick(8500);  // break in bus continuity
        transfer(i, 8000 + i * 130);
    }
    assert(list.receivedAt == 1270);
    for (unsigned i = 0; i < 10; ++i) transfer(i, 10000 + i * 130);
    assert(list.receivedAt == 11170);
    HcpFaults::Entry e = {};
    assert(!e.validDate());
    e.packed = (24u << 20) | (2u << 16) | (29u << 11);
    assert(e.validDate());
    e.packed += 1u << 20;
    assert(!e.validDate());
}

static void testDriveHint() {
    HcpSession<int> s;
    uint8_t status[27] = {};
    assert(s.liveHint(1) == HcpHint::Unknown);
    status[20] = 0x14; // Light and unrelated flags.
    s.onStatus(status, 100);
    assert(s.liveHint(100) == HcpHint::Off);
    for (uint8_t bits = 0x10; bits <= 0x30; bits += 0x10) {
        status[19] = bits;
        s.onStatus(status, 200);
        assert(s.liveHint(200) == HcpHint::On);
    }
    assert(s.liveHint(199 + HcpLink::STATUS_MS) == HcpHint::On);
    assert(s.liveHint(200 + HcpLink::STATUS_MS) == HcpHint::Unknown);
    status[19] = 0;
    s.onStatus(status, 3000);
    assert(s.liveHint(3000) == HcpHint::Off);
    s.pause = HcpPause::Requested;
    assert(s.liveHint(3000) == HcpHint::Unknown);
}

int main(int argc, char **argv) {
    testDriveHint();
    testPeriodicDiagnostics();
    testDriveStatistics();
    testDriveClock();
    testDriveFaults();
    testLatestStoredFault();
    testManualFaultRead();
    testBusSettings();
    testIdentity();
    testDrivePadding();
    testDriveModel();
    for (int i = 1; i < argc; ++i) replay(argv[i]);
    using namespace HcpFrame;
    // Recorded SupraMatic E4 status and command poll, including RTU CRC.
    uint8_t status[] = {0,0x10,0x9d,0x31,0,9,18,0x41,0,0,0,0x40,0x60,8,0,0,0,0,0,0x10,4,0,1,0,0,0xc3,0xaa};
    uint8_t poll[] = {2,0x17,0x9c,0xb9,0,8,0x9c,0x41,0,2,4,0x50,3,0,0,0xf7,0x24};
    assert(classify(status, sizeof(status), 2) == Result::Request);
    assert(classify(poll, sizeof(poll), 2) == Result::Request);
    assert(classify(poll, sizeof(poll), 3) == Result::Other);
    assert(classify(poll, 2, 2) == Result::Malformed);
    poll[7] ^= 1;
    assert(classify(poll, sizeof(poll), 2) == Result::CrcError);

    HcpLink link;
    HcpSlot<int> slot;
    bool release;
    const int cmd = 1;
    assert(!slot.enqueue(link, 1, &cmd, 0, false));
    assert(!strcmp(link.health(1), "no_rx"));
    link.lastByte = 10;
    assert(!strcmp(link.health(10), "no_frame"));
    link.lastFrame = 11;
    assert(!strcmp(link.health(11), "no_status"));
    link.lastStatus = 12;
    assert(!strcmp(link.health(12), "no_poll"));
    assert(!slot.poll(link, 20, release));
    assert(!strcmp(link.health(20), "ok"));
    assert(slot.enqueue(link, 25, &cmd, .5f, false));
    assert(!slot.enqueue(link, 26, &cmd, .2f, false));
    assert(link.rejected == 2 && slot.target == .5f);
    assert(slot.poll(link, 85, release) == &cmd && !release);
    assert(slot.poll(link, 150, release) == &cmd && !release);
    assert(slot.poll(link, 215, release) == &cmd && release);
    assert(!slot.pending && slot.target == .5f);
    assert(slot.enqueue(link, 220, &cmd, 0, true));
    assert(slot.target == .5f);
    // First returning poll must never consume a stale command.
    assert(!slot.poll(link, 715, release));
    assert(!slot.pending && !slot.target && link.expired == 1);
    assert(slot.enqueue(link, 716, &cmd, .3f, false));
    assert(slot.poll(link, 780, release) == &cmd);
    slot.expire(link, 1300);
    assert(!slot.pending && !slot.pressedAt && !slot.target && link.expired == 2);
    assert(!slot.poll(link, 1400, release));
    assert(!link.recoverIfDue(9999));
    assert(link.recoverIfDue(10012));  // Only status missing.
    assert(!link.recoverIfDue(70011));
    assert(link.recoverIfDue(70012));
    link.lastStatus = link.lastPoll = 130012;
    assert(!link.recoverIfDue(130012));
    link.lastStatus = 140012;
    assert(link.recoverIfDue(140012));  // Only polls missing.
    const uint64_t rollover = 1ULL << 32;
    link.lastStatus = link.lastPoll = rollover - 1;
    assert(link.ready(rollover + 10));
    assert(!link.ready(rollover + 500));

    poll[7] ^= 1;
    struct Command { uint16_t commandRegPlus2Value = 0x210, commandEndPlus2Value = 0x110,
                              commandRegPlus3Value = 0, commandEndPlus3Value = 0; };
    Command open;
    HcpSession<Command> session;
    session.onStatus(status, 100);
    assert(session.flags == 0x1004 && session.stationary);
    auto answer = [&](uint8_t *request, uint64_t now) {
        HcpReply out;
        session.reply(request, now, out);
        assert(out.size <= sizeof(out.bytes) && !checksum(out.bytes, out.size));
        return out;
    };
    auto idle = answer(poll, 120);
    assert(idle.bytes[6] == 1 && !idle.bytes[7]);
    assert(session.enqueue(121, &open, 0, false));
    uint8_t scan[] = {2,0x17,0x9c,0xb9,0,5,0x9c,0x41,0,3,6,0x90,2,0,0,0,0,0,0};
    const uint8_t legacy[] = {5,4,0x30,0x10,0xff,0xa8,0x45};
    const uint8_t gateway[] = {0x2e,5,0x20,8,0,0,0};
    assert(!memcmp(answer(scan, 125).bytes + 6, legacy, sizeof(legacy)));
    session.gateway = true;
    session.address = 42;
    scan[0] = poll[0] = 42;
    auto gw = answer(scan, 126);
    assert(gw.bytes[0] == 42 && !memcmp(gw.bytes + 6, gateway, sizeof(gateway)));
    poll[12] = 4;
    assert(answer(poll, 130).bytes[6] == 0xfe && !session.slot.pressedAt);
    poll[12] = 3;
    assert(answer(poll, 135).bytes[7] == 2);
    assert(answer(poll, 235).bytes[7] == 1);
    assert(session.enqueue(240, &open, .5f, false));
    session.prepare(241, true);
    assert(!session.slot.pending && !session.slot.target && !session.enqueue(242, &open, 0, false));
    auto pausing = answer(poll, 245);
    assert(pausing.bytes[6] == 0x29 && pausing.bytes[7] == 0 && pausing.bytes[8] == 42);
    scan[12] = 4;
    scan[13] = 0x19;
    scan[15] = 2;
    assert(!answer(scan, 250).confirms);
    scan[15] = 42;
    auto ack = answer(scan, 251);
    assert(ack.confirms && ack.bytes[3] == 0x10 && ack.bytes[6] == 0xfd);
    session.pause = HcpPause::Timeout;
    assert(!answer(scan, 252).confirms && answer(poll, 253).bytes[6] == 1);
    session.pause = HcpPause::Idle;
    session.prepare(255, false);
    assert(session.pause == HcpPause::Disabled);
    session.pause = HcpPause::Idle;
    session.prepare(5000, true);
    assert(session.pause == HcpPause::Offline);
    session.pause = HcpPause::Idle;
    session.link.lastStatus = session.link.lastPoll = 5500;
    session.readySince = 100;
    assert(session.enqueue(5501, &open, 0, false));
    assert(answer(poll, 5502).bytes[6] == 1);
    assert(answer(poll, 5603).bytes[6] == 1);
    auto query = answer(poll, 5660);
    assert(query.bytes[6] == 0x22 && query.bytes[7] == 5);
    assert(answer(poll, 5720).bytes[6] == 1);
    auto &id = session.identity;
    const auto *text = reinterpret_cast<const uint8_t *>("123456789012345678901234B6");
    id.transfer(128, 12, text, 14, 5721);
    assert(!id.serial[0]);
    id.transfer(1, 12, text + 14, 12, 5722);
    assert(!strcmp(id.serial, (const char *)text));
    assert(answer(poll, 5780).bytes[7] == 6);
    id.transfer(2, 13, (const uint8_t *)"v4.22       ", 12, 5800);
    assert(!strcmp(id.version, "v4.22") && !id.wanted);
    assert(!session.refreshIdentity(9000)); // stale
    session.link.lastStatus = session.link.lastPoll = 9300;
    session.stationary = false;
    assert(!session.refreshIdentity(9302));
    session.stationary = true;
    session.pause = HcpPause::Requested;
    assert(!session.refreshIdentity(9302));
    session.pause = HcpPause::Idle;
    assert(session.enqueue(9302, &open, 0, false));
    assert(!session.refreshIdentity(9303));
    answer(poll, 9310);
    answer(poll, 9410);
    assert(session.refreshIdentity(9411) && !session.refreshIdentity(9412));
    assert(answer(poll, 9450).bytes[7] == 5);
    // Full FC17 transfer, including register offsets, RTU checksum and ACK.
    uint8_t frame[31] = {42,0x17,0x9c,0xb9,0,2,0x9c,0x41,0,9,18,0x82,4,0x0c,0};
    auto transfer = [&](const uint8_t *payload, uint8_t n, uint64_t now) {
        frame[9] = 2 + n / 2;
        frame[10] = 4 + n;
        memcpy(frame + 15, payload, n);
        const uint16_t sum = checksum(frame, 15 + n);
        frame[15 + n] = sum & 255;
        frame[16 + n] = sum >> 8;
        assert(classify(frame, 17 + n, 42) == Result::Request);
        const auto ack = answer(frame, now);
        assert(ack.size == 9 && ack.bytes[3] == (frame[11] & 127));
        assert(ack.bytes[5] == 4 && ack.bytes[6] == 0xfd);
    };
    transfer(text, 14, 9460);
    transfer(text, 6, 9461);
    assert(id.firstValid && !id.live && id.rejected == 1);
    frame[11] = 3;
    transfer(text + 14, 12, 9470);
    assert(id.live && !strcmp(id.serial, (const char *)text));
    assert(answer(poll, 9500).bytes[7] == 6);
    frame[13] = 0x0d;
    transfer((const uint8_t *)"002535-00.ab", 12, 9510);
    assert(!strcmp(id.version, "002535-00.ab") && !id.wanted);

    HcpIdentity retry;
    assert(retry.request(1) == 5 && !retry.request(2));
    retry.transfer(128, 12, text, 14, 1);
    retry.interrupted();
    retry.transfer(0, 12, text, 12, 2);
    assert(!retry.serial[0] && retry.request(30001) == 5);
    assert(retry.request(60001) == 5 && retry.request(90001) == 6);
    HcpHistory history;
    HcpTiming timing;
    for (unsigned i = 1; i < 16; ++i) history.tick(i * 1000, true).polls = i;
    timing.record(10000, history.tick(15100, true));
    timing.record(50001, history.tick(15200, true));
    history.tick(16000, false);
    history.tick(17000, false);
    assert(history.losses == 1 && history.loss[0].polls == 5 && history.loss[10].maxUs == 50001);
    assert(timing.over10 == 1 && timing.over20 == 1 && timing.over50 == 1);
    assert(hcpTailUs(0) == 191 && hcpTailUs(255) == 35);
    // Even CRC-valid malformed read counts must not reach reply().
    poll[5] = 9;
    uint16_t crc = checksum(poll, sizeof(poll) - 2);
    poll[15] = crc & 255;
    poll[16] = crc >> 8;
    assert(classify(poll, sizeof(poll), 42) == Result::Malformed);
}
