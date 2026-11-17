#include <mir_reference_ports/source_catalogue.h>
#include <array>

namespace mir_reference_ports {
namespace {
constexpr std::array pins{
    SourcePin{SourceLibrary::Aubio,"aubio","aubio/aubio","ad5cf975aed08cc4562dd008cf9f83b12b82ffb8"},
    SourcePin{SourceLibrary::Gist,"gist","adamstark/Gist","d6a921b3cd3a642123767a7c27699ac160fe8fd1"},
    SourcePin{SourceLibrary::LibXtract,"libxtract","jamiebullock/LibXtract","92721a48382c7d46418ae284b618e8b52aed2e61"},
    SourcePin{SourceLibrary::RubberBand,"rubber_band","breakfastquay/rubberband","e4296ac80b1170018a110bc326fd0d45a0eb27d6"},
    SourcePin{SourceLibrary::Essentia,"essentia","MTG/essentia","23ae7baddecfc3227ba23ad69fa11f73ac5293a4"},
    SourcePin{SourceLibrary::Librosa,"librosa","librosa/librosa","51a1c911c2305eba3411f9f80137d5b09d8f139f"},
    SourcePin{SourceLibrary::Libfmp,"libfmp","meinardmueller/libfmp","ed057ba7f884e0fb267809707b2657ca034359a6"},
    SourcePin{SourceLibrary::Silvet,"silvet","cannam/silvet","830d348f8571749745040af1325409932fd25cb1"},
    SourcePin{SourceLibrary::NnlsChroma,"nnls_chroma","c4dm/nnls-chroma","4c5f214a75cb354f8d8c933e161377c5b4d83713"}
};
constexpr std::array groups{
    ReferenceGroup{1,SourceLibrary::Aubio,"TSS and adaptive whitening"},
    ReferenceGroup{2,SourceLibrary::Aubio,"Spectral descriptors and complete onset detection"},
    ReferenceGroup{3,SourceLibrary::Aubio,"Native pitch methods and mono notes"},
    ReferenceGroup{4,SourceLibrary::Gist,"Onset, frequency-domain features and Yin"},
    ReferenceGroup{5,SourceLibrary::LibXtract,"Twenty-one approved spectral and pitch functions"},
    ReferenceGroup{6,SourceLibrary::RubberBand,"PercussiveAudioCurve and BinClassifier"},
    ReferenceGroup{7,SourceLibrary::Essentia,"Spectral peaks, harmonics, salience and tuning"},
    ReferenceGroup{8,SourceLibrary::Essentia,"Mono pitch and audio-to-MIDI"},
    ReferenceGroup{9,SourceLibrary::Essentia,"MultiPitchKlapuri and MultiPitchMelodia"},
    ReferenceGroup{10,SourceLibrary::Essentia,"Complete native melody and contour pipelines"},
    ReferenceGroup{11,SourceLibrary::Essentia,"HPCP, key and chord pipelines"},
    ReferenceGroup{12,SourceLibrary::Librosa,"Yin, pYin and piptrack"},
    ReferenceGroup{13,SourceLibrary::Librosa,"Native harmonic-percussive separation"},
    ReferenceGroup{14,SourceLibrary::Librosa,"Chroma STFT, CQT, CENS and Tonnetz"},
    ReferenceGroup{15,SourceLibrary::Libfmp,"Chord templates and HMM/Viterbi"},
    ReferenceGroup{16,SourceLibrary::Silvet,"Complete Live and HQ note transcription"},
    ReferenceGroup{17,SourceLibrary::NnlsChroma,"Complete NNLS Chroma and Chordino"}
};
}
std::span<const SourcePin> source_pins() noexcept { return pins; }
const SourcePin* source_pin(SourceLibrary library) noexcept {
    for (const auto& pin:pins) if (pin.library==library) return &pin;
    return nullptr;
}
std::span<const ReferenceGroup> reference_groups() noexcept { return groups; }
bool valid_operation_kind(SourceLibrary library,std::string_view kind) noexcept {
    const auto* pin=source_pin(library);
    if (!pin || !kind.starts_with("mir.")) return false;
    kind.remove_prefix(4);
    if (!kind.starts_with(pin->slug) || kind.size()<=pin->slug.size()+1) return false;
    return kind[pin->slug.size()]=='.';
}
}
