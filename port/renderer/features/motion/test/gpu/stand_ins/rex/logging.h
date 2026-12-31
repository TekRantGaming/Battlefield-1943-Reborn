// Stand in for ReXGlue's log: errors are counted (the test expects none), the rest is not said.
#pragma once

extern int g_reference_errors;
#define REXLOG_INFO(...) ((void)0)
#define REXLOG_WARN(...) ((void)0)
#define REXLOG_ERROR(...) ((void)++g_reference_errors)
