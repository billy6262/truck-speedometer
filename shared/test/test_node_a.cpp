/*
 * Runs the real SensorNode.ino, including the ESP32 port in node_svc.h, on a PC
 * against simulated hardware (sim.h). From the repository root:
 *
 *   g++ -std=c++11 -Wall -DARDUINO_ARCH_ESP32 -Ishared/test/stub shared/test/test_node_a.cpp -o test_node_a
 */
#include "sim.h"
#include "../../SensorNode/SensorNode.ino"

static bus_wheel_t last_wheel()
{
    bus_wheel_t w = {};
    std::vector<sent_t> v = with_id(BUS_ID_WHEEL);
    if (!v.empty())
        memcpy(&w, v.back().m.data, sizeof w);
    return w;
}

static void cfg(int32_t value, uint8_t seq)
{
    bus_cfg_set_t m = {BUS_NODE_A, BUS_PARAM_K_SENSOR, value, seq};
    can_sent.clear();
    rx(BUS_ID_CFG_SET, &m, sizeof m);
    run_ms(5);
}

static void boot()
{
    can_txq.clear();
    can_rxq.clear();
    can_sent.clear();
    wheelFrame.started = false;
    wheelFrame.seq = 0;
    setup();
}

int main()
{
    bus_wheel_t w;
    std::vector<sent_t> v;
    size_t i, p;

    /* Boot, stationary: frames at once, not valid until the standstill is certain */
    boot();
    CHECK(svcReady && can_cfg.tx_queue_len == 16 && can_cfg.rx_queue_len == 16);
    CHECK(svc.desc_crc == 0xFBF9 && port.hal.serial == 0xCCDDEEFF);
    run_ms(400);
    w = last_wheel();
    CHECK(with_id(BUS_ID_WHEEL).size() >= 19);
    CHECK(!(w.flags & BUS_FLAG_VALID) && w.wheel_mph_x10 == 0xFFFF && w.vr_hz_x10 == 0xFFFF);
    run_ms(500);
    w = last_wheel();
    CHECK(w.flags == (BUS_FLAG_VALID | BUS_FLAG_SIGNAL_LOST) && w.wheel_mph_x10 == 0 && w.vr_hz_x10 == 0);
    CHECK(node_svc_err_code(&svc) == 0);

    /* 50 Hz, seq +1 */
    can_sent.clear();
    run_ms(2000);
    v = with_id(BUS_ID_WHEEL);
    CHECK(v.size() >= 99 && v.size() <= 101);
    for (i = 1; i < v.size(); i++)
    {
        CHECK(v[i].m.data_length_code == 6 && v[i].m.data[5] == (uint8_t)(v[i - 1].m.data[5] + 1));
        CHECK(v[i].t - v[i - 1].t >= 18000 && v[i].t - v[i - 1].t <= 22000);
    }

    /* K = 5.0: 625 Hz = 125 mph, and slow speeds a 100 ms count couldn't resolve */
    static const double hz[] = {625, 313, 52.3, 7.4, 3.0};
    for (i = 0; i < 5; i++)
    {
        pulse_hz = hz[i];
        run_ms(5000);
        w = last_wheel();
        CHECK(w.flags == BUS_FLAG_VALID);
        CHECK(fabs(w.vr_hz_x10 - hz[i] * 10) <= 1 + hz[i] * 0.02);
        CHECK(fabs(w.wheel_mph_x10 - hz[i] * 2) <= 1 + hz[i] * 0.004);
    }

    /* Stop: falls early, zero and SIGNAL_LOST within the timeout, no tail */
    pulse_hz = 300;
    run_ms(2000);
    pulse_hz = 0;
    run_ms(300);
    w = last_wheel();
    CHECK(w.flags == BUS_FLAG_VALID && w.vr_hz_x10 <= 60);
    run_ms(500);
    w = last_wheel();
    CHECK(w.flags == (BUS_FLAG_VALID | BUS_FLAG_SIGNAL_LOST) && w.wheel_mph_x10 == 0);

    /* Stopped while micros() wraps (71 min): stays stopped */
    sim_us += 4294967296ull - 3000000; /* just short of one wrap since the last edge */
    can_sent.clear();
    run_ms(5000);
    v = with_id(BUS_ID_WHEEL);
    CHECK(v.size() > 200);
    for (i = 0; i < v.size(); i++)
        CHECK((v[i].m.data[4] & BUS_FLAG_SIGNAL_LOST) && v[i].m.data[0] == 0 && v[i].m.data[1] == 0);
    /* ... and pulling away starts cleanly, even if the first edge lands 2 ms "after" the old one */
    sim_us = g_lastEdgeUs + 4294967296ull * 3 + 2000;
    can_sent.clear();
    sim_isr();
    pulse_hz = 50;
    run_ms(3000);
    v = with_id(BUS_ID_WHEEL);
    for (i = 0; i < v.size(); i++)
        CHECK((v[i].m.data[0] | v[i].m.data[1] << 8) <= 103);
    CHECK(abs((int)last_wheel().wheel_mph_x10 - 100) <= 1);

    /* Config over CAN: acked, stored, used at once */
    cfg(10000, 0x11);
    v = with_id(0x581);
    CHECK(v.size() == 1 && !memcmp(v[0].m.data, "\x01\x10\x10\x27\x00\x00\x00\x11", 8));
    CHECK(flash.size() == 1 && flash.count("p10"));
    run_ms(100);
    CHECK(abs((int)last_wheel().wheel_mph_x10 - 50) <= 1);
    cfg(499, 0x12);
    v = with_id(0x581);
    CHECK(v.size() == 1 && v[0].m.data[6] == BUS_CFG_BAD_VALUE && kSensorMilli == 10000);

    /* Extended frames with the same number are ignored */
    {
        bus_cfg_set_t m = {BUS_NODE_A, BUS_PARAM_K_SENSOR, 20000, 1};
        rx(BUS_ID_CFG_SET, &m, sizeof m, true);
        run_ms(5);
        CHECK(kSensorMilli == 10000);
    }
    /* The hardware filter drops data frames and other nodes' acks */
    can_rxq.clear();
    rx(0x130, "\0\0\0\0\0\0", 6);
    rx(0x581, "\0\0\0\0\0\0", 6);
    CHECK(can_rxq.empty());

    /* Broadcast NODE_INFO after its jitter */
    {
        bus_svc_req_t q = {BUS_NODE_BROADCAST, BUS_SVC_NODE_INFO, 0, 0, {0, 0, 0}, 1};
        sim_random = 40;
        can_sent.clear();
        rx(BUS_ID_SVC_REQ, &q, sizeof q);
        run_ms(38);
        CHECK(with_id(0x681).empty());
        run_ms(10);
        v = with_id(0x681);
        CHECK(v.size() == 5);
        CHECK(!memcmp(v[0].m.data, "\x01\x02\x00\x00\x02\x01\x03\x00", 8));
        CHECK(!memcmp(v[1].m.data, "\x01\x02\x00\x01\xF9\xFB\x00\x00", 8));
        CHECK(!memcmp(v[3].m.data + 4, "NODE", 4) && !memcmp(v[4].m.data + 4, " A\0\0", 4));
    }

    /* Descriptor fetch while driving: parts in order, data frames undisturbed */
    can_txq_max = 0;
    for (i = 0; i < 3; i++)
    {
        bus_svc_req_t q = {BUS_NODE_A, BUS_SVC_CHANNEL_DESC, (uint8_t)i, 0, {0, 0, 0}, 1};
        can_sent.clear();
        rx(BUS_ID_SVC_REQ, &q, sizeof q);
        run_ms(100);
        v = with_id(0x681);
        CHECK(v.size() == 12);
        for (p = 0; p < v.size(); p++)
            CHECK(v[p].m.data[2] == i && v[p].m.data[3] == p);
        CHECK(v.size() == 12 && v[11].t - v[0].t < 10000);
        v = with_id(BUS_ID_WHEEL);
        CHECK(v.size() >= 4 && v.size() <= 6);
        for (p = 1; p < v.size(); p++)
            CHECK(v[p].t - v[p - 1].t <= 22000);
    }
    CHECK(can_txq_max <= 5);

    /* Reboot keeps K_sensor */
    kSensorMilli = 0;
    boot();
    CHECK(kSensorMilli == 10000 && node_svc_err_code(&svc) == 0);

    /* Console */
    run_ms(3000);
    CHECK(console("k?") == "K_sensor=10.000 Hz/mph\n");
    CHECK(fabs(atof(console("s?").c_str() + 6) - 5.0) < 0.1);
    console("cal 10");
    CHECK(abs(kSensorMilli - 5000) <= 30);
    console("k 9.5");
    CHECK(kSensorMilli == 9500);
    console("k 99");
    console("k nan");
    console("k");
    CHECK(kSensorMilli == 9500);
    CHECK(console("st?") == "node 1 fw 1 serial CCDDEEFF err 0x0000\n");
    CHECK(console("bogus") == "?\n");
    CHECK(console(std::string(200, 'x')) == "?\n"); /* too long: no overflow */
    pulse_hz = 0;
    run_ms(1500);
    CHECK(console("cal 10").substr(0, 10) == "cal failed" && kSensorMilli == 9500);

    /* Flash fails: value in use and reported; after a reboot, default + STATUS bit */
    flash_ok = false;
    cfg(7000, 0x30);
    v = with_id(0x581);
    CHECK(v.size() == 1 && v[0].m.data[6] == BUS_CFG_SAVE_FAILED && kSensorMilli == 7000);
    boot();
    CHECK(kSensorMilli == 5000 && node_svc_err_code(&svc) == BUS_ERR_NVS);
    flash_ok = true;
    boot();
    CHECK(kSensorMilli == 9500);

    /* Nobody else on the bus: no backlog of old data builds up */
    run_ms(1000);
    can_acked = false;
    pulse_hz = 100;
    can_txq_max = 0;
    run_ms(5000);
    CHECK(can_txq_max >= 1 && can_txq_max <= 2);
    CHECK(node_svc_err_code(&svc) == BUS_ERR_CAN);
    can_acked = true;
    can_sent.clear();
    run_ms(1000);
    v = with_id(BUS_ID_WHEEL);
    CHECK(v.size() >= 49 && v.size() <= 52);
    for (i = 1; i < v.size(); i++)
        CHECK(v[i].m.data[5] == (uint8_t)(v[i - 1].m.data[5] + 1));
    run_ms(3000);
    CHECK(node_svc_err_code(&svc) == 0);

    /* Bus-off: waits 100, 200, 400 ... 1000 ms, always comes back */
    static const uint32_t wait[] = {100, 200, 400, 800, 1000, 1000};
    run_ms(6000);
    for (i = 0; i < 6; i++)
    {
        const uint32_t before = can_recoveries;
        const uint64_t t0 = sim_us;
        can_state = TWAI_STATE_BUS_OFF;
        can_tec = 256;
        can_txq.clear();
        while (can_recoveries == before && sim_us - t0 < 3000000)
            run_ms(1);
        CHECK(can_recoveries == before + 1);
        CHECK(llabs((long long)(sim_us - t0) - (long long)wait[i] * 1000) <= 2000);
        run_ms(50);
        CHECK(can_state == TWAI_STATE_RUNNING);
    }
    can_sent.clear();
    run_ms(500);
    CHECK(with_id(BUS_ID_WHEEL).size() >= 24);
    /* ... is reported for 60 s */
    run_ms(58000);
    CHECK(node_svc_err_code(&svc) == BUS_ERR_CAN);
    run_ms(3000);
    CHECK(node_svc_err_code(&svc) == 0);
    /* ... does not come back when millis() wraps (49 days) */
    sim_us = ((uint64_t)port.t_busoff + 4294967296ull) * 1000;
    run_ms(100);
    CHECK(node_svc_err_code(&svc) == 0);
    /* ... and the wait is short again after running normally */
    {
        const uint32_t before = can_recoveries;
        can_state = TWAI_STATE_BUS_OFF;
        run_ms(110);
        CHECK(can_recoveries == before + 1);
    }

    printf("%d checks, %d failed\n", g_checks, g_fails);
    return g_fails != 0;
}
