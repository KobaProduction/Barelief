// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <core_app/numeric_shared_rhythm_frontend.h>
#include <core_app/numeric_librosa_rhythm.h>
#include <span>

namespace full_comparison {
enum class AubioAcfArm { Automatic, EveryWindow, DueOnly, Progressive };
struct Config {
    rhythm_frontend::Profile frontend;
    std::uint32_t source_rate=48000,packet_samples=4096;
    bool observer=true;
    librosa_rhythm::Config librosa;
    bool aubio_btrack_pair=false;
    AubioAcfArm aubio_acf=AubioAcfArm::Automatic;
};
// Metadata describes returned public ports, including aliases. The collector
// converts events according to encoding, never according to private node IDs.
struct Output {
    std::string key,semantic;
    rhythm_frontend::Port port;
    std::string policy="unsupported",time_basis="diagnostic";
    rhythm_frontend::Port snapshot;
    // -1 means scalar/first row; -2 explicitly selects the newest vector row.
    int scalar_index=-1;
    std::string unit="values";
    // Optional same-frame nonzero decision required before publishing an event.
    rhythm_frontend::Port gate;
    double event_offset_seconds=0;
};
struct Method {
    std::string family,variant,label,confidence_meaning,configuration;
    std::vector<Output> outputs;
    bool tempo_supported=false;
};
struct Composition {
    examples::Builder graph;
    rhythm_frontend::Ports frontend;
    rhythm_frontend::ObserverPorts observer;
    std::vector<Method> methods;
    Config configuration;
    // Complete framed PCM publication; timing closes after all sibling routes.
    rhythm_frontend::Port analysis_frame;
    // The independent Librosa Fourier tempogram is the ready-task pilot.
    domain::NodeId ready_tempogram=-1;
};
// The default builds every method. The pair keeps only Aubio frequency content
// and BTrack positive complex difference with their shared compact observer.
// Stable disjoint ranges: prefix10000, observer11000, librosa12000,
// aubio13000..13159, btrack14000..14079, madmom20000, essentia21000.
Composition make(const Config& = {});
void retain_dependencies(domain::NumericProcessingGraph&,std::span<const domain::NodeId> roots);
NumericExampleGraph finish_example(Composition&&);
NumericExampleGraph example(const Config& = {});
}
