/* Minimal fake Arduino so a sketch can run on a PC (see sim.h). */
#pragma once
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>

#define IRAM_ATTR
#define INPUT 0
#define RISING 1
enum
{
    D2 = 2,
    D9 = 9,
    D10 = 10,
    A0 = 17,
    A1 = 18,
    A2 = 19
};

extern uint64_t sim_us; /* simulated time since boot */
inline uint32_t micros() { return (uint32_t)sim_us; }
inline uint32_t millis() { return (uint32_t)(sim_us / 1000); }
inline void noInterrupts() {}
inline void interrupts() {}
inline void pinMode(int, int) {}
inline int digitalPinToInterrupt(int p) { return p; }
inline int digitalPinToGPIONumber(int p) { return p; }
extern void (*sim_isr)();
inline void attachInterrupt(int, void (*f)(), int) { sim_isr = f; }

extern float sim_mv[64]; /* analog inputs, by pin */
inline uint32_t analogReadMilliVolts(int p) { return (uint32_t)sim_mv[p]; }
inline void analogReadResolution(int) {}

struct SimSerial
{
    std::string in, out;
    void begin(int) {}
    int available() { return (int)in.size(); }
    int read()
    {
        int c = in[0];
        in.erase(0, 1);
        return c;
    }
    void println(const char *s) { out += std::string(s) + "\n"; }
    void printf(const char *f, ...)
    {
        char b[256];
        va_list a;
        va_start(a, f);
        vsnprintf(b, sizeof b, f, a);
        va_end(a);
        out += b;
    }
};
extern SimSerial Serial;
