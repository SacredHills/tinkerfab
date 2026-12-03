#pragma once
// Telling an AI app where TinkerFab's helper program is.
#include "core/Document.h"

#include <QString>
#include <QStringList>

class QWidget;

namespace tf {

// tinkerfab-mcp, beside the application.
QString helperPath();

// The settings an AI app needs, as JSON to paste.
QString setupText();

// Claude Desktop settings files on this computer.
QStringList claudeConfigFiles();

// The same for Windows, given %APPDATA% and %LOCALAPPDATA%. There is more than
// one place it may be, depending on the version and how it was installed.
QStringList windowsClaudeConfigFiles(const QString& appData, const QString& localAppData);

// Add TinkerFab to one settings file, leaving everything else in it alone. The
// old file is kept beside it with ".backup" added.
Status addToConfig(const QString& file);

void showAiSetup(QWidget* parent);

} // namespace tf
