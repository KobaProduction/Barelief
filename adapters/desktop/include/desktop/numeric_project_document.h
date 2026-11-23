#pragma once
#include <domain/processing_contracts.h>
#include <desktop/numeric_project_types.h>
#include <project_storage/project_source.h>
#include <QByteArray>
#include <QByteArrayView>
#include <QString>
#include <QJsonObject>
#include <optional>
#include <span>

namespace desktop {
struct NumericProjectSourceAccess {
    static project_storage::OwnedProjectSource& source(NumericProjectDocument&);
    static const project_storage::OwnedProjectSource& source(const NumericProjectDocument&) noexcept;
};

// Known typed snapshots for editor clipboard/undo. Never a whole-project writer.
NumericDocumentResult encode_numeric_node(const domain::ConfiguredProcessingNode&, QByteArray&);
NumericDocumentResult decode_numeric_node(QByteArrayView, domain::ConfiguredProcessingNode&);
NumericDocumentResult encode_numeric_graph(const domain::NumericProcessingGraph&, QByteArray&);
NumericDocumentResult decode_numeric_graph(QByteArrayView, domain::NumericProcessingGraph&);
// Editor/preset snapshot boundary: graph5/processing4, canonical or typed QtNodes.
// On failure out is unchanged. File schema4 remains a separate storage edition.
NumericDocumentResult decode_numeric_editor_graph(QByteArrayView, domain::NumericProcessingGraph&);
NumericDocumentResult read_numeric_draft(const NumericProjectDocument&, domain::NumericProcessingGraph&);
// A fresh project may have no applied graph. Absence clears out on success;
// malformed input leaves out unchanged. Loading never performs Apply.
NumericDocumentResult read_numeric_applied(const NumericProjectDocument&, std::optional<domain::NumericProcessingGraph>&);
NumericDocumentResult stage_numeric_draft(const NumericProjectDocument&, const domain::NumericProcessingGraph&, NumericProjectDocument&);
// Replace only the supplied stable node IDs. Connectivity and unrelated nodes
// remain source-owned; an empty update keeps an aliased document untouched.
NumericDocumentResult stage_numeric_nodes(const NumericProjectDocument&,std::span<const domain::ConfiguredProcessingNode>,NumericProjectDocument&);

// Construct a fresh canonical document from explicit graph/presentation values.
// No filesystem access, load fallback or Apply; caller selects missing-file startup.
NumericDocumentResult create_numeric_project(const domain::NumericProcessingGraph&, const NumericDraftPresentation&,
                                             NumericProjectDocument&);
// Fresh first-run project with the supplied canonical graph as draft and a
// builtin-test-signal preset. Caller gates missing local config; no I/O/Apply.
NumericDocumentResult create_numeric_startup_project(const domain::NumericProcessingGraph&, NumericProjectDocument&);

NumericDocumentResult load_numeric_project(const QString& path, NumericProjectDocument&, domain::NumericProcessingGraph&);
} // namespace desktop
