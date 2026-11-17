// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <rhythm_reference_ports/aubio_peak_picker.h>
#include <rhythm_reference_ports/pcm_onset_sequence.h>
#include <rhythm_reference_ports/spectral_whitening.h>
#include <string_view>
namespace mir_classical_ports::aubio {
using OnsetPipeline=rhythm_reference_ports::PreparedPcmOnsetSequence;
using OnsetObservation=rhythm_reference_ports::PcmOnsetObservation;
using OnsetConfig=rhythm_reference_ports::PcmOnsetSequenceConfig;
using OnsetDescriptor=rhythm_reference_ports::PreparedOnsetDescriptor;
using AdaptiveWhitening=rhythm_reference_ports::PreparedSpectralWhitening;
using PeakPicker=rhythm_reference_ports::PreparedAubioPeakPicker;
bool onset_method(std::string_view,rhythm_reference_ports::OnsetRecipe&) noexcept;
// Source constructor also accepts the seven statistical specdesc methods.
// Static callbacks reuse their exact implementation; Energy supplies only the
// unchanged source fallback controls (threshold .3, no compression/whitening).
bool onset_source_config(std::string_view,OnsetConfig&) noexcept;
}
