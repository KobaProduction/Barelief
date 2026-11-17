// Regression for rejected input updates retaining a valid source binding.
#include "mir_reference_ports/essentia/native_processor.h"
#include <iostream>
using namespace mir_reference_ports::essentia;
int main() {
 try {
  auto stage=make_processor("Inharmonicity");
  stage->set_input("frequencies",RealVector{100.f,200.f});
  stage->set_input("magnitudes",RealVector{1.f,1.f});
  stage->compute();
  const auto before=std::get<float>(stage->output("inharmonicity"));
  if(before!=0.f) return 1;
  bool rejected=false;
  try{stage->set_input("frequencies",std::vector<std::int32_t>{123,999});}
  catch(const std::exception&){rejected=true;}
  if(!rejected) return 2;
  bool unavailable=false;
  try{stage->output("inharmonicity");}catch(const std::logic_error&){unavailable=true;}
  if(!unavailable) return 3;
  stage->compute();
  if(std::get<float>(stage->output("inharmonicity"))!=before) return 4;
  rejected=false;
  try{stage->set_input("unknown",RealVector{1.f});}catch(const std::exception&){rejected=true;}
  if(!rejected) return 5;
  stage->compute();
  if(std::get<float>(stage->output("inharmonicity"))!=before) return 6;
  stage->set_input("frequencies",RealVector{200.f,400.f});
  stage->compute();
  if(std::get<float>(stage->output("inharmonicity"))!=0.f) return 7;
  std::cout<<"PASS: rejected-type binding, unavailable stale output, unknown name, recovery\n";
  return 0;
 }catch(const std::exception& error){std::cerr<<error.what()<<'\n';return 10;}
}
