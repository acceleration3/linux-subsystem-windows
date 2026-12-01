#include "lsw/base/log.hpp"
#include "lsw/base/logger.hpp"
#include "lsw/host/app/app.hpp"
#include "lsw/host/app/cli_parser.hpp"
#include "lsw/host/cli/command_line.hpp"
#include "lsw/host/services/startup_header.hpp"

#include <QCoreApplication>

namespace {

void name_application() {
    QCoreApplication::setApplicationName(QStringLiteral("lsw-manager"));
    QCoreApplication::setOrganizationName(QStringLiteral("lsw"));
    QCoreApplication::setOrganizationDomain(QStringLiteral("lsw"));
    QCoreApplication::setApplicationVersion(::lsw::host::services::StartupHeader::version());
}

}  // namespace

int main(int argc, char** argv) {
    ::lsw::host::app::CliOptions options;
    {
        QCoreApplication parsing{argc, argv};
        name_application();
        auto areas = ::lsw::host::cli::CommandLine::standard();
        if (areas.handles(parsing.arguments())) {
            ::lsw::base::Logger::init("cli");
            if (!::lsw::base::Logger::level_overridden()) {
                ::lsw::base::Logger::set_level(spdlog::level::err);
            }
            return static_cast<int>(areas.run(parsing.arguments()));
        }
        options = ::lsw::host::app::CliParser::parse(parsing.arguments());
    }
    ::lsw::base::Logger::init("manager");
    ::lsw::host::app::App app{argc, argv};
    app.set_cli_options(std::move(options));
    return app.run();
}
