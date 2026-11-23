#include <mir_libfmp_ports/chords.h>

int main() {
    const auto labels = mir_libfmp_ports::get_chord_labels();
    const auto templates = mir_libfmp_ports::generate_chord_templates();
    return labels.size() == 24 && !templates.empty() &&
           templates.front().size() == labels.size() ? 0 : 1;
}
