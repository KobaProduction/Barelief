// SPDX-License-Identifier: ISC
#pragma once
#include <mir_librosa_ports/native.h>
#include <mir_native_runtime/settings.h>
#include <mir_native_runtime/execution.h>
#include <cmath>
namespace mir_librosa_native::detail {
namespace rt = mir_native_runtime;
namespace source = mir_librosa_ports;
double number(const rt::Settings &, std::string_view, double);
std::optional<double> optional_number(const rt::Settings &, std::string_view, std::optional<double>);
std::size_t size(const rt::Settings &, std::string_view, std::size_t);
std::optional<std::size_t> optional_size(const rt::Settings &, std::string_view, std::optional<std::size_t>);
bool boolean(const rt::Settings &, std::string_view, bool);
std::string text(const rt::Settings &, std::string_view, std::string);
source::Window window(const rt::Settings &, std::string_view, std::string = "hann");
source::StftConfig frontend(const rt::Settings &, const source::FourierService &);
source::YinConfig yin_config(const rt::Settings &, const source::FourierService &);
source::PyinConfig pyin_config(const rt::Settings &, const source::FourierService &);
source::PiptrackConfig piptrack_config(const rt::Settings &);
source::HpssConfig hpss_config(const rt::Settings &);
std::optional<source::FeatureMatrix> mapping_window(const rt::Settings &);
source::ChromaStftConfig stft_chroma_config(const rt::Settings &);
source::ChromaCqtConfig cq_chroma_config(const rt::Settings &, const source::FourierService &,
                                         const dsp_kernels::ResamplerBackendFactory *);
source::CensConfig cens_config(const rt::Settings &, const source::FourierService &,
                               const dsp_kernels::ResamplerBackendFactory *);
} // namespace mir_librosa_native::detail
