// Test-only exact ordered source calls, without a synthetic source EOF API.
#pragma once
#include <iomanip>
struct SequenceStep { std::string action; std::vector<std::string> arguments; };
std::vector<SequenceStep> sequence_steps(const std::string& path) {
    std::ifstream input(path);if(!input)throw std::runtime_error("Cannot open ordered calls");
    std::vector<SequenceStep> result;std::string line;
    while(std::getline(input,line)) {
        std::istringstream row(line);SequenceStep step;if(!(row>>step.action))continue;
        std::string value;while(row>>std::quoted(value))step.arguments.push_back(value);
        result.push_back(std::move(step));
    }
    return result;
}
Case sequence_case(const std::string& method,const std::string& prefix,
    const std::vector<std::string>& arguments) {
    std::vector<std::string> words{"observer",method,prefix};words.insert(words.end(),arguments.begin(),arguments.end());
    std::vector<char*> pointers;for(auto& word:words)pointers.push_back(word.data());
    return parse(static_cast<int>(pointers.size()),pointers.data());
}
Case sequence_config(int argc,char** argv) {
    if(argc<5)throw std::runtime_error("sequence METHOD PREFIX CALLS [PARAMETERS]");
    std::vector<std::string> arguments;for(int i=5;i<argc;++i)arguments.emplace_back(argv[i]);
    return sequence_case(argv[2],argv[3],arguments);
}
