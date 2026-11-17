// Test-only small closure for bounds-checked segmentation contracts.
#include "algorithmfactory.h"
#include "pitchcontoursegmentation.h"
#include "framecutter.h"
#include "rms.h"
namespace mir_essentia_native::standard {
Algorithm* AlgorithmFactory::create_unconfigured(const std::string& name) {
    if(name=="PitchContourSegmentation") return new PitchContourSegmentation;
    if(name=="FrameCutter") return new FrameCutter;
    if(name=="RMS") return new RMS;
    throw EssentiaException("Outside checked segmentation test closure: ",name);
}
}
