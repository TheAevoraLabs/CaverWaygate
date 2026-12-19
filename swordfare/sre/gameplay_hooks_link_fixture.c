/* SPDX-License-Identifier: GPL-3.0-only */
/* Link-time fixture only. This must never be executed by the runner. */
#define PLACEHOLDER(name) void name(void) { __builtin_trap(); }
PLACEHOLDER(GlossHookByName)
PLACEHOLDER(GlossOpen)
PLACEHOLDER(GlossSymbol)
PLACEHOLDER(GlossHookDisable)
PLACEHOLDER(GlossHookEnable)
PLACEHOLDER(GlossHookDelete)
PLACEHOLDER(GlossClose)
PLACEHOLDER(ProHookSymbol)
PLACEHOLDER(GlossHookGetOriglFunc)
PLACEHOLDER(GlossHookGetPrevHook)
PLACEHOLDER(GlossHookGetNextHook)
PLACEHOLDER(GlossHookGetTotalCount)
