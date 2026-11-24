/*
 * Runs the real EngineNode.ino on a PC against simulated hardware (sim.h).
 * The CAN port, config and service rules are covered by test_node_a.cpp and
 * test_protocol.c; this covers what is specific to the engine node.
 *
 *   g++ -std=c++11 -Wall -DARDUINO_ARCH_ESP32 -Ishared/test/stub shared/test/test_engine.cpp -o test_engine
 */
#include "sim.h"
#include "../../EngineNode/EngineNode.ino"

static bus_engine1_t e1()
{
    bus_engine1_t e = {};
    std::vector<sent_t> v = with_id(BUS_ID_ENGINE1);
    if (!v.empty())
        memcpy(&e, v.back().m.data, sizeof e);
    return e;
}
static bus_engine2_t e2()
{
    bus_engine2_t e = {};
    std::vector<sent_t> v = with_id(BUS_ID_ENGINE2);
    if (!v.empty())
        memcpy(&e, v.back().m.data, sizeof e);
    return e;
}
static uint8_t cfg(uint8_t param, int32_t value, uint8_t seq)
{
    bus_cfg_set_t m = {BUS_NODE_ENGINE, param, value, seq};
    can_sent.clear();
    rx(BUS_ID_CFG_SET, &m, sizeof m);
    run_ms(5);
    std::vector<sent_t> v = with_id(0x583);
    return v.size() == 1 ? v[0].m.data[6] : 0xFF;
}

int main()
{
    std::vector<sent_t> v;
    size_t i;

    sim_mv[A0] = 1500;
    sim_mv[A1] = 1500;
    sim_mv[A2] = 1500;
    setup();
    CHECK(svcReady && svc.desc_crc == 0xF903);

    /* Rates and start offsets */
    run_ms(2000);
    v = with_id(BUS_ID_ENGINE1);
    CHECK(v.size() == 40 && v[0].t >= 5000 && v[0].t < 7000);
    for (i = 1; i < v.size(); i++)
        CHECK(v[i].t - v[i - 1].t >= 45000 && v[i].t - v[i - 1].t <= 55000 && v[i].m.data[5] == (uint8_t)i);
    v = with_id(BUS_ID_ENGINE2);
    CHECK(v.size() == 20 && v[0].t >= 15000 && v[0].t < 17000);

    /* Engine off: rpm 0, signal lost, senders valid */
    CHECK(e1().rpm == 0 && e1().flags == (BUS_FLAG_VALID | BUS_FLAG_SIGNAL_LOST) && e1().coolant_c_x10 == 550);
    CHECK(e2().oil_kpa == 350 && e2().oil_c_x10 == 700 && e2().flags == BUS_FLAG_VALID);
    /* rpm is "not available", not 0, until that is known */
    v = with_id(BUS_ID_ENGINE1);
    CHECK(v[5].m.data[0] == 0xFF && v[5].m.data[1] == 0xFF && v[5].m.data[2] == (550 & 0xFF));

    /* Tach: 2 pulses per rev, 50 Hz = 1500 rpm */
    pulse_hz = 50;
    run_ms(4000);
    CHECK(abs((int)e1().rpm - 1500) <= 5 && e1().flags == BUS_FLAG_VALID);
    pulse_hz = 20; /* idle-ish, 600 rpm */
    run_ms(4000);
    CHECK(abs((int)e1().rpm - 600) <= 3);
    CHECK(cfg(BUS_PARAM_TACH_PPR, 4, 1) == BUS_CFG_OK);
    run_ms(200);
    CHECK(abs((int)e1().rpm - 300) <= 3);
    CHECK(cfg(BUS_PARAM_TACH_PPR, 2, 2) == BUS_CFG_OK);
    /* Ringing 50 us after each real edge is not counted */
    {
        const uint32_t n = g_tachCount;
        for (i = 0; i < 100; i++)
        {
            sim_us += 10000;
            sim_isr();
            sim_us += 50;
            sim_isr();
        }
        CHECK(g_tachCount - n == 100);
    }
    run_ms(500);
    pulse_hz = 0;
    run_ms(1000);
    CHECK(e1().rpm == 0 && (e1().flags & BUS_FLAG_SIGNAL_LOST));

    /* Trim */
    CHECK(cfg(BUS_PARAM_COOLANT_TRIM, -25, 3) == BUS_CFG_OK);
    CHECK(cfg(BUS_PARAM_OILP_TRIM, 10, 4) == BUS_CFG_OK);
    run_ms(200);
    CHECK(e1().coolant_c_x10 == 525 && e2().oil_kpa == 360);

    /* Curve upload takes effect at commit */
    CHECK(cfg(BUS_PARAM_OILP_CURVE, bus_curve_pack(0, 1000, 0), 5) == BUS_CFG_OK);
    CHECK(cfg(BUS_PARAM_OILP_CURVE, bus_curve_pack(1, 2000, 100), 6) == BUS_CFG_OK);
    run_ms(200);
    CHECK(e2().oil_kpa == 360);
    CHECK(cfg(BUS_PARAM_OILP_CURVE, bus_curve_pack(BUS_CURVE_COMMIT, 0, 2), 7) == BUS_CFG_OK);
    run_ms(200);
    CHECK(e2().oil_kpa == 60);
    CHECK(flash.count("p35") == 1 && flash.count("p36") == 0);

    /* A short glitch to the rail is ignored */
    sim_mv[A0] = 3200;
    run_ms(200);
    CHECK(e1().coolant_c_x10 == 525 && !(e1().flags & BUS_FLAG_FAULT));
    sim_mv[A0] = 1500;
    run_ms(200);

    /* Open coolant sender: only that channel, FAULT, STATUS bit; RPM still valid */
    sim_mv[A0] = 3200;
    run_ms(500);
    CHECK(e1().coolant_c_x10 == -32768 && e1().rpm == 0 && (e1().flags & (BUS_FLAG_FAULT | BUS_FLAG_VALID)) == 5);
    CHECK(!(e2().flags & BUS_FLAG_FAULT) && node_svc_err_code(&svc) == BUS_ERR_ENGINE_COOLANT);
    /* Shorted oil pressure too */
    sim_mv[A1] = 0;
    run_ms(500);
    CHECK(e2().oil_kpa == 0xFFFF && e2().oil_c_x10 == 700 && (e2().flags & BUS_FLAG_FAULT));
    CHECK(node_svc_err_code(&svc) == (BUS_ERR_ENGINE_COOLANT | BUS_ERR_ENGINE_OILP));
    sim_mv[A2] = 3300;
    run_ms(500);
    CHECK(node_svc_err_code(&svc) == 0x70 && e2().oil_c_x10 == -32768);

    /* Reconnected: straight to the new value, no blend with the old one */
    sim_mv[A0] = 2400;
    sim_mv[A1] = 1500;
    sim_mv[A2] = 1500;
    run_ms(120);
    CHECK(e1().coolant_c_x10 == -35 - 25 && e2().oil_c_x10 == 700);
    CHECK(node_svc_err_code(&svc) == 0);

    /* Filter: a step settles within about 250 ms */
    sim_mv[A2] = 1700;
    run_ms(350);
    CHECK(abs(e2().oil_c_x10 - 540) <= 3);

    /* A sender missing from power-up is reported too, and kept values survive the reboot */
    for (sender_t *s : SENDERS)
    {
        s->mv = NAN;
        s->fault = false;
    }
    sim_mv[A0] = 3200;
    can_sent.clear();
    setup();
    run_ms(250);
    CHECK(!(e1().flags & BUS_FLAG_FAULT) && e1().coolant_c_x10 == -32768);
    run_ms(300);
    CHECK((e1().flags & BUS_FLAG_FAULT) && node_svc_err_code(&svc) == BUS_ERR_ENGINE_COOLANT);
    CHECK(oilP.trim == 10 && oilP.curve.y[1] == 100 && tachPpr == 2);

    /* Console */
    CHECK(console("ppr 3") == "ppr=3, stored\n" && tachPpr == 3);
    CHECK(console("ppr 0") == "ppr=3, out of range (1 to 60)\n" && tachPpr == 3);
    CHECK(console("mv?").substr(0, 11) == "coolant=nan");
    CHECK(console("st?") == "node 3 fw 1 serial CCDDEEFF err 0x0010\n");

    printf("%d checks, %d failed\n", g_checks, g_fails);
    return g_fails != 0;
}
