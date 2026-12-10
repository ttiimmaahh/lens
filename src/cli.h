#pragma once

#include <QStringList>

// The commands that need no window: `lens status`, `lens watch`, `lens relay
// …` and `lens default …`. The bar widget runs `lens watch` and the relay
// actions; an agent can drive Lens the same way.

// Whether these arguments (without the program name) are a command-line
// command rather than opening the window.
bool isCliCommand(const QStringList &arguments);

// Runs the command and returns the exit code: 0 on success, 1 on a failure
// (reported on stderr), 2 on a usage mistake.
int runCli(const QStringList &arguments);
