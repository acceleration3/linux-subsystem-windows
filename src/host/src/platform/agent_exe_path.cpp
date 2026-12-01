#include "lsw/host/platform/agent_exe_path.hpp"

#include "lsw/host/platform/build_artifact.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>

namespace lsw::host::platform {

QString AgentExePath::locate() {
    return locate_build_artifact(
        QStringLiteral("LSW_AGENT_EXE"),
        QStringLiteral("/../../../build-agent/src/agent/lsw-guest-agent.exe"),
        QStringLiteral("/../share/lsw/guest/lsw-guest-agent.exe"));
}

QString AgentExePath::winget_metadata() {
    const QString named = qEnvironmentVariable("LSW_WINGET_METADATA");
    if (!named.isEmpty() && QFile::exists(named)) {
        return named;
    }
    const QString agent = locate();
    if (agent.isEmpty()) {
        return {};
    }
    const QString beside =
        QFileInfo{agent}.absoluteDir().filePath(QString::fromLatin1(kWingetMetadataFile));
    return QFile::exists(beside) ? beside : QString{};
}

}
