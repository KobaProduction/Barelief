// SPDX-License-Identifier: ISC
#include "pitch_internal.h"
#include <boost/math/special_functions/beta.hpp>
#include <boost/math/policies/policy.hpp>
namespace mir_librosa_ports::detail {
namespace {
using SourcePolicy =
    boost::math::policies::policy<boost::math::policies::promote_float<false>,
                                  boost::math::policies::promote_double<false>,
                                  boost::math::policies::max_root_iterations<400>,
                                  boost::math::policies::discrete_quantile<boost::math::policies::real>>;
}
double beta_cdf(double x, double a, double b) {
    // scipy.stats.beta rejects invalid shape parameters before invoking betainc.
    if (!(a > 0) || !(b > 0))
        return std::numeric_limits<double>::quiet_NaN();
    if (x <= 0)
        return 0;
    if (x >= 1)
        return 1;
    return boost::math::ibeta(a, b, x, SourcePolicy{});
}
} // namespace mir_librosa_ports::detail
