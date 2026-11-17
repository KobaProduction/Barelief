// SPDX-License-Identifier: AGPL-3.0-or-later
#include "runner_export.h"
#include <mir_native_execution/reference_registry.h>
#include <cstdio>
#include <new>
#include <system_error>

namespace {
namespace cli = mir_reference_cli;
namespace rt = mir_native_runtime;

enum class Mode { Catalogue, Describe, Run };
struct Options {
    Mode mode;
    std::string_view operand;
    std::filesystem::path output;
};

cli::PreparedKinds prepared_kinds() {
    cli::PreparedKinds kinds;
    for (const auto& registration : mir_native_execution::reference_prepared_registrations())
        kinds.insert(registration.kind);
    return kinds;
}

void print_method(const rt::MethodDescription& method, const cli::PreparedKinds& prepared) {
    std::printf("%s\t%s\t%s\t%s\t%s\t%s\t%s\n", method.kind.c_str(), method.library.c_str(),
        method.source_name.c_str(), method.revision.c_str(), cli::mode_name(method.mode),
        cli::reset_name(method.native_reset), prepared.contains(method.kind) ? "registered" : "absent");
}

int catalogue(const rt::Registry& registry, const cli::PreparedKinds& prepared) {
    std::puts("kind\tlibrary\tsource_name\trevision\tcold_mode\tnative_reset\tprepared_registration");
    for (const auto& method : registry.catalogue()) print_method(method, prepared);
    return 0;
}

void help(std::FILE* stream) {
    std::fputs(
        "Usage: mir_reference_inspect --catalogue\n"
        "       mir_reference_inspect --describe KIND [--output FILE]\n"
        "       mir_reference_inspect --run REQUEST.cbor [--output FILE]\n"
        "       mir_reference_inspect --help\n"
        "Use --catalogue to list registered kinds. Describe and run write versioned CBOR.\n"
        "Format: docs/reference/mir-reference-runner.md\n", stream);
}

Options options(int argc, char** argv) {
    cli::require(argc >= 2, "missing command");
    const std::string_view command = argv[1];
    if (command == "--catalogue" && argc == 2) return {Mode::Catalogue, {}, {}};
    cli::require(command == "--run" || command == "--describe", "unknown command or command arguments");
    cli::require(argc == 3 || (argc == 5 && std::string_view(argv[3]) == "--output"), "invalid command arguments");
    cli::require(argv[2][0] != '\0' && (argc != 5 || argv[4][0] != '\0'), "empty command argument");
    return {command == "--run" ? Mode::Run : Mode::Describe, argv[2],
        argc == 5 ? std::filesystem::path(argv[4]) : std::filesystem::path{}};
}

void print_error(std::string_view phase, const rt::Error& error) {
    const auto code = cli::code_name(error.code);
    std::fprintf(stderr, "%.*s: %.*s", static_cast<int>(phase.size()), phase.data(), static_cast<int>(code.size()), code.data());
    if (!error.source_class.empty()) std::fprintf(stderr, " (%s)", error.source_class.c_str());
    std::fprintf(stderr, ": %s\n", error.message.c_str());
}

int deliver(const Options& config, const cli::Report& report) {
    cli::write_binary(config.output, report.document);
    if (report.error.code == rt::Code::Ok) return 0;
    print_error(report.phase, report.error);
    return 1;
}

bool same_file(const std::filesystem::path& request, const std::filesystem::path& output) {
    if (output.empty()) return false;
    std::error_code error;
    return request == output || std::filesystem::equivalent(request, output, error);
}

cli::Report request_report(const rt::Registry& registry, const Options& config, const cli::PreparedKinds& prepared) {
    const std::filesystem::path request(config.operand);
    try {
        return cli::run_report(registry, cli::Request(request), prepared);
    } catch (const cli::RequestError& error) {
        return cli::error_report("request", {rt::Code::InvalidArgument, {}, error.what()});
    }
}

int invoke(const Options& config) {
    if (config.mode == Mode::Run && same_file(std::filesystem::path(config.operand), config.output))
        throw cli::OutputError("request and result refer to the same file");
    std::shared_ptr<const rt::Registry> registry;
    auto error = mir_native_execution::make_reference_registry(registry);
    if (error.code != rt::Code::Ok) {
        if (config.mode != Mode::Catalogue)
            return deliver(config, cli::error_report("registry", std::move(error), config.mode == Mode::Describe));
        print_error("registry", error);
        return 1;
    }
    const auto prepared = prepared_kinds();
    if (config.mode == Mode::Catalogue) return catalogue(*registry, prepared);
    if (config.mode == Mode::Describe)
        return deliver(config, cli::describe_report(*registry, config.operand, prepared));
    return deliver(config, request_report(*registry, config, prepared));
}

int safe_invoke(const Options& config) {
    try {
        return invoke(config);
    } catch (const cli::OutputError& error) {
        std::fprintf(stderr, "output: output_error: %s\n", error.what());
    } catch (const std::bad_alloc&) {
        std::fputs("runner: allocation_failure: allocation failed\n", stderr);
    } catch (const std::exception& error) {
        std::fprintf(stderr, "runner: internal_error: %s\n", error.what());
    }
    return 1;
}
}

int main(int argc, char** argv) {
    if (argc == 2 && std::string_view(argv[1]) == "--help") {
        help(stdout);
        return 0;
    }
    try {
        return safe_invoke(options(argc, argv));
    } catch (const std::exception& error) {
        std::fprintf(stderr, "arguments: invalid_argument: %s\n", error.what());
        help(stderr);
        return 2;
    }
}
