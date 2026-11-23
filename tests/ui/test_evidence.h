#pragma once
#include <QCoreApplication>
#include <QDir>
#include <stdexcept>

namespace test_fixture {
// The running test binary belongs to the active ignored build tree.
// Generated renderer evidence must never change source-tree build identity.
inline QDir evidence_directory(const QString& category) {
    const QDir binary(QCoreApplication::applicationDirPath());
    QDir output(binary.absoluteFilePath(QStringLiteral("test-evidence/")+category));
    if(!output.mkpath(QStringLiteral(".")))throw std::runtime_error("Cannot create test evidence directory");
    return output;
}
}
