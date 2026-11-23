// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <memory>

namespace dataflow_runtime {struct NumericRuntimeProfile;}
namespace dsp_graph_adapters {class TempogramRowExecutor;}

namespace rhythm_graph_adapters {
dataflow_runtime::NumericRuntimeProfile with_host_reference_operations(
    dataflow_runtime::NumericRuntimeProfile,std::shared_ptr<const dsp_graph_adapters::TempogramRowExecutor> = {});
void select_host_reference_speex(dataflow_runtime::NumericRuntimeProfile&) noexcept;
void attach_host_reference_fourier(dataflow_runtime::NumericRuntimeProfile&);
}
