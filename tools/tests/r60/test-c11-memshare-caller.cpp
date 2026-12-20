/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Standalone ABI check only. No entry points, constructor or running service. */
#include "PlrC11Memshare.h"
static_assert(sizeof(PlrMsState)==8800 && alignof(PlrMsState)==8, "place owner state off-stack");
static_assert(sizeof(PlrMsReply)==38, "one owned frame");
struct PlrMsContract {
    decltype(&plr_ms_bind) bind;
    decltype(&plr_ms_begin) begin;
    decltype(&plr_ms_finish) finish;
    decltype(&plr_ms_invalidate) invalidate;
};
extern "C" const PlrMsContract plr_ms_cpp_contract = {
    plr_ms_bind, plr_ms_begin, plr_ms_finish, plr_ms_invalidate
};
