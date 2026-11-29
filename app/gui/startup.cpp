// SPDX-License-Identifier: MIT
#include "startup.h"

#include <QLocalSocket>

#include <algorithm>

#ifdef Q_OS_UNIX
#include <unistd.h>
#endif

bool msigcStartHiddenRequested(const QStringList &args) {
    return args.contains(QStringLiteral("--start-hidden"));
}

QString msigcStartupSocketName() {
#ifdef Q_OS_UNIX
    return QStringLiteral("msi-gc-gui-%1").arg(static_cast<unsigned long>(::getuid()));
#else
    return QStringLiteral("msi-gc-gui");
#endif
}

bool msigcNotifyRunningInstance(const QString &socketName) {
    QLocalSocket socket;
    socket.connectToServer(socketName);
    if (!socket.waitForConnected(150)) return false;
    socket.write("show\n");
    socket.flush();
    socket.waitForBytesWritten(150);
    return true;
}

bool msigcIsApplyFailure(const QString &output) {
    return output.startsWith(QStringLiteral("error:"));
}

bool msigcShouldRevealWindow(bool hidden, const QStringList &applyOutputs) {
    if (!hidden) return true;
    return std::any_of(applyOutputs.cbegin(), applyOutputs.cend(), msigcIsApplyFailure);
}
