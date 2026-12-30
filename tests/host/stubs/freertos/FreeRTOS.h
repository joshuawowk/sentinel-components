/* Host test stub (see README.md): one thread, so critical sections only count how deep they are. */
#pragma once
typedef int portMUX_TYPE;
__attribute__((weak)) int t_critical;
#define portMUX_INITIALIZER_UNLOCKED 0
#define portENTER_CRITICAL(m) ((void)(m), (void)t_critical++)
#define portEXIT_CRITICAL(m) ((void)(m), (void)t_critical--)
