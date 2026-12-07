#pragma once

#include <QString>
#include <QStringList>
#include <QTextStream>

class HyprClient;

namespace Cli {

// Returns true when arguments ask for a headless CLI action (or --help /
// --version) rather than opening the graphical window.
bool isCliInvocation(int argc, char *argv[]);

// Runs a CLI command against the given Hyprland client, undo store path, and
// optional settings store path. Returns 0 on success and 1 on error, writing
// errors to `err`.
int run(const QStringList &arguments, HyprClient &client, const QString &undoFilePath, QTextStream &out,
        QTextStream &err, const QString &settingsFilePath = {});

} // namespace Cli
