/* Isolate Windows timing APIs from the Cypress header's BOOL typedef. */
#include <windows.h>
#include <stdint.h>

uint64_t CYPRESS_MonotonicMilliseconds(void) { return (uint64_t)GetTickCount64(); }
void CYPRESS_SleepOneMillisecond(void) { Sleep(1); }
