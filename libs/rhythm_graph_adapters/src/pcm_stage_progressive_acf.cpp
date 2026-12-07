// SPDX-License-Identifier: AGPL-3.0-or-later
#include "pcm_stage_operations.h"
#include <algorithm>
#include <bit>
#include <cfenv>
#include <cfloat>
#include <limits>
#if defined(__MINGW64__) && defined(__SSE2__)
#include <xmmintrin.h>
#endif

namespace rhythm_graph_adapters::detail {
static_assert(ContextAcfProgress::width*(ContextAcfProgress::width+1)/2 ==
    ContextAcfProgress::period*ContextAcfProgress::pairs_per_slot);
constexpr auto smallest_prefix=ContextAcfProgress::width-ContextAcfProgress::period+1;
static_assert(smallest_prefix*(smallest_prefix+1)/2 >=
    (ContextAcfProgress::period-1)*ContextAcfProgress::pairs_per_slot);

bool progressive_autocorrelation_supported() noexcept {
#if defined(__MINGW64__) && defined(__GNUC__) && defined(__x86_64__) && defined(__SSE2__) && \
    !defined(__FMA__) && !defined(__FMA4__) && !defined(__FAST_MATH__) && __FINITE_MATH_ONLY__ == 0 && FLT_EVAL_METHOD == 0
    // Both direct and sliced folds use ordinary Float32 multiply then add on
    // this build. A backend with a different arithmetic contract needs proof.
    return std::numeric_limits<float>::is_iec559;
#else
    return false;
#endif
}
namespace {
bool nearest_rounding() noexcept {
#if defined(__MINGW64__) && defined(__SSE2__)
    // MinGW's fegetround reads x87. The early dot must use nearest SSE
    // arithmetic and must not trap on work the due-only path would defer.
    constexpr auto controls=_MM_ROUND_MASK|_MM_MASK_MASK;
    return std::fegetround()==FE_TONEAREST && (_mm_getcsr()&controls)==(_MM_ROUND_NEAREST|_MM_MASK_MASK);
#else
    return false;
#endif
}
bool safe_operand(float value) noexcept {
    const auto magnitude=std::bit_cast<std::uint32_t>(value)&0x7fffffffu;
    // Nonzero products and partials are multiples of 2^-124 or coarser.
    // Separate slot execution therefore cannot depend on denormal handling.
    return !magnitude || (magnitude>=std::bit_cast<std::uint32_t>(0x1p-39f) &&
        magnitude<=std::bit_cast<std::uint32_t>(0x1p50f));
}
}
void ContextAcfProgress::abandon() noexcept {
    slot=newer=lag=0;previous={};
}
bool ContextAcfProgress::eligible(const dataflow_runtime::NumericOperationInput& raw,std::size_t current_slot) const noexcept {
    if(current_slot<1 || current_slot>period || raw.contiguous_float32.size()!=width ||
       !nearest_rounding() || !std::ranges::all_of(raw.contiguous_float32,safe_operand))return false;
    return current_slot==1 || (slot+1==current_slot && raw.overlap.previous_rows()==width &&
        raw.overlap.prefix_rows()==width-1 && dataflow_runtime::numeric_operation_consecutive(previous,raw.origin));
}
void ContextAcfProgress::slice(std::span<const float> raw,std::span<float> sums) noexcept {
    // Triangular traversal visits each lag's original ascending sample order.
    // At slot m the first W-(P-m) due samples already exist in this window.
    const auto due_prefix=raw.subspan(period-slot);
    for(std::size_t index=0;index<pairs_per_slot;++index){
        sums[lag]+=due_prefix[newer]*due_prefix[newer-lag];
        if(++lag>newer){++newer;lag=0;}
    }
}
bool ContextAcfProgress::accumulate(const dataflow_runtime::NumericOperationInput& raw,std::size_t current_slot,
    std::span<float> sums) noexcept {
    if(!eligible(raw,current_slot)){abandon();return false;}
    if(current_slot==1){
        abandon();
        std::ranges::fill(sums,0.f);
    }
    slot=current_slot;slice(raw.contiguous_float32,sums);
    if(slot==period)
        for(std::size_t index=0;index<width;++index)sums[index]/=float(width-index);
    return true;
}
void ContextAcfProgress::commit(const dataflow_runtime::NumericOperationOrigin& origin) noexcept {
    if(slot==period)abandon();
    else if(slot)previous=origin;
}
}
