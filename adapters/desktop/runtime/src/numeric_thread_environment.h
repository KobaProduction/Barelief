#pragma once
#include <cfenv>
#if defined(_M_X64) || defined(__SSE__) || (defined(_M_IX86_FP) && _M_IX86_FP>=1)
#include <xmmintrin.h>
#endif
namespace pipeline::numeric_engine_detail {
inline bool initialize_numeric_thread() noexcept {
    if(std::fesetenv(FE_DFL_ENV)!=0 || std::fesetround(FE_TONEAREST)!=0 || std::fegetround()!=FE_TONEAREST)return false;
#if defined(_M_X64) || defined(__SSE__) || (defined(_M_IX86_FP) && _M_IX86_FP>=1)
    constexpr unsigned subnormal_flags=(1u<<15)|(1u<<6);
    _mm_setcsr(_mm_getcsr()&~subnormal_flags);
    return (_mm_getcsr()&subnormal_flags)==0;
#else
    return true;
#endif
}
}
