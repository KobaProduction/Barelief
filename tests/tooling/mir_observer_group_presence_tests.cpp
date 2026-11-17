// SPDX-License-Identifier: GPL-2.0-or-later
#include "event_columns.h"
#include <filesystem>
#include <fstream>
#include <iostream>
namespace {
using Features=mir_source_time::SourceFeatureSet;
void capture(const std::filesystem::path& prefix,const Features& features) {
    std::vector<mir_e_test::EventColumns> events(2);mir_e_test::CallGroups groups;
    mir_e_test::append(events,features,7,&groups);
    mir_observer_v2::Writer writer(prefix.string());events[1].write(writer,"group");groups.write(writer);writer.finish();
}
std::string bytes(const std::filesystem::path& path) {std::ifstream input(path,std::ios::binary);return {std::istreambuf_iterator<char>(input),{}};}
}
int main(int argc,char** argv) {
    if (argc!=2) return 2;
    const std::filesystem::path root(argv[1]);std::filesystem::create_directories(root);
    Features missing,present{{1,{}}},nonempty{{1,{{}}}};
    capture(root/"missing",missing);capture(root/"present",present);capture(root/"nonempty",nonempty);
    if (!missing.empty() || present.size()!=1 || !present.at(1).empty() || nonempty.at(1).size()!=1) return 3;
    if (bytes(root/"missing.group_present.bin")==bytes(root/"present.group_present.bin")) return 4;
    if (bytes(root/"missing.featureGroups.values.bin")==bytes(root/"present.featureGroups.values.bin")) return 5;
    if (bytes(root/"present.featureGroupSizes.values.bin")==bytes(root/"nonempty.featureGroupSizes.values.bin")) return 6;
    std::cout<<"Absent/present-empty/nonempty, process call identity and const map observation PASS\n";
}
