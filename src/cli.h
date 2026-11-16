#pragma once

#include <QStringList>

namespace Cli {
// True when the arguments name a command that runs without a window.
bool isCommand(const QStringList &arguments);
// Runs it, printing to stdout and errors to stderr; returns the exit code.
int run(const QStringList &arguments);
}
