#include "lsw/host/services/host_services.hpp"

#include "lsw/base/log.hpp"
#include "lsw/host/apps/desktop_launcher.hpp"
#include "lsw/host/link/agent_reply.hpp"
#include "lsw/host/platform/dolphin_places.hpp"
#include "lsw/host/platform/gtk_bookmarks.hpp"
#include "lsw/host/platform/guest_smb_share.hpp"
#include "lsw/host/platform/qemu_process.hpp"
#include "lsw/host/services/domain_inputs.hpp"
#include "lsw/host/services/guest_starter.hpp"
#include "lsw/host/services/startup_header.hpp"
#include "lsw/linkproto/commands.hpp"
#include "lsw/linkproto/envelope.hpp"
#include "lsw/linkproto/features.hpp"

#include <QDir>
#include <QSet>
#include <chrono>
#include <nlohmann/json.hpp>
#include <optional>
#include <utility>

namespace lsw::host::services {

namespace {

using K = config::ManagerSettings::Key;

constexpr std::chrono::milliseconds kShutdownSwitchTimeout{4000};

const QSet<QString>& integration_keys() {
    static const QSet<QString> keys = {
        K::kMenuCategory,  K::kPublishEntries, K::kFileAssociations, K::kSmbEnabled,  K::kGuestUser,
        K::kGuestPassword, K::kShareScope,     K::kBookmarkDolphin,  K::kBookmarkGtk,
    };
    return keys;
}

}

HostServices::HostServices(QObject* parent)
    : QObject(parent), settings_(this), manager_settings_(this),
      pending_changes_(manager_settings_, this), vms_(this), libvirt_(this),
      lifecycle_(libvirt_, this), rpc_(this), guest_probe_(rpc_),
      status_(libvirt_, lifecycle_, rpc_, guest_probe_, settings_, manager_settings_, this),
      shells_(rpc_, status_, this), app_errors_(rpc_, this),
      clipboard_(rpc_, status_, manager_settings_, this),
      guest_update_(settings_, status_, rpc_, this), upkeep_(status_, rpc_, guest_update_, this),
      release_check_(status_, StartupHeader::number(), {}, this),
      network_offer_(status_, manager_settings_, pending_changes_, this), guest_balloon_(libvirt_),
      balloon_(status_, guest_balloon_, this), usb_(lifecycle_, status_, manager_settings_, this),
      host_shutdown_(lifecycle_, status_, this),
      app_configs_(QDir(settings_.data_dir()).filePath("apps"), this), log_store_(this),
      vm_logs_(settings_.vm_logs_dir()), logging_(settings_, manager_settings_, log_store_, this),
      agent_log_levels_(status_, rpc_, manager_settings_, logging_.verbosity(), this),
      log_collector_(
          settings_, manager_settings_, rpc_,
          [this] {
              SystemReport::Inputs inputs;
              inputs.shipped_release = status_.update().shipped_release;
              inputs.guest_release = status_.update().guest_release;
              inputs.agent_online = status_.vm().agent_online();
              inputs.domain_xml = lifecycle_.domain_xml(status_.vm().uuid);
              return inputs;
          },
          this),
      log_cleaner_(
          settings_, rpc_, log_store_, [this] { return status_.vm().agent_online(); },
          [this] { return status_.vm().running(); }, this),
      mirrors_(rpc_, this), app_launcher_(rpc_, mirrors_, this),
      one_to_one_(manager_settings_, guest_display(), this),
      packages_(rpc_, QDir(settings_.config_dir()).filePath(QStringLiteral("packs")),
                PackagesService::HostCatalog{settings_.cache_dir(), {}}, this),
      automation_qmp_(lifecycle_,
                      [this]() -> std::optional<QUuid> {
                          const config::VmRecord* vm = vms_.primary();
                          return vm != nullptr ? std::optional<QUuid>(vm->uuid) : std::nullopt;
                      }),
      automation_(rpc_, automation_qmp_,
                  QDir(settings_.cache_dir()).filePath(QStringLiteral("automation"))),
      vm_scope_(QStringLiteral("lsw-vm")),
      mirror_scope_(QStringLiteral("lsw-mirror")),
      priority_(
          manager_settings_, vm_scope_, mirror_scope_, process_threads_,
          [this] { return platform::QemuProcess::pid_of(status_.vm().uuid); }, this) {
    log_store_.attach(rpc_);

    lifecycle_.set_before_start([this] { vm_logs_.prepare_start(); });
    lifecycle_.set_avgpu_log_path(settings_.vm_avgpu_log_path());
    lifecycle_.set_gpu_log_env([this] {
        const QString level = config::LogVerbosity::effective(
            manager_settings_, config::LogVerbosity::Part::Gpu);
        return vm::Lifecycle::GpuLogEnv{config::LogVerbosity::dxvk_level(level),
                                        config::LogVerbosity::vkd3d_level(level)};
    });

    connect(&manager_settings_, &config::ManagerSettings::changed, this,
            [this](const QString& key) {
                if (integration_keys().contains(key)) {
                    apply_integrations();
                }
            });

    connect(&upkeep_, &GuestUpkeep::features_known, this, [this](const QStringList& features) {
        const bool boot_display = features.contains(QLatin1String(linkproto::feature::kBootDisplay));
        if (manager_settings_.bool_value(config::ManagerSettings::Key::kGuestBootDisplay) != boot_display) {
            LSW_INFO("the guest agent {} the boot screen's monitor; the guest {} a boot screen from its next start",
                     boot_display ? "keeps off" : "does not keep off", boot_display ? "gets" : "loses");
            manager_settings_.set_value(config::ManagerSettings::Key::kGuestBootDisplay, boot_display);
        }
    });
    connect(&mirrors_, &mirror::GuestMirrors::desktop_opened, &one_to_one_,
            &OneToOneDesktop::opened);
    connect(&mirrors_, &mirror::GuestMirrors::desktop_resized, &one_to_one_,
            &OneToOneDesktop::resized);
    connect(&mirrors_, &mirror::GuestMirrors::desktop_closed, &one_to_one_,
            &OneToOneDesktop::closed);
    connect(&mirrors_, &mirror::GuestMirrors::host_started, &priority_,
            &VmPriority::mirror_started);
    connect(&mirrors_, &mirror::GuestMirrors::host_ended, &priority_, &VmPriority::mirror_ended);
    connect(&priority_, &VmPriority::changed, this,
            [this] { status_.set_priority(priority_.status()); });
    status_.set_priority(priority_.status());
    connect(&status_, &StatusHub::changed, this, [this](StatusHub::Area area) {
        if (area == StatusHub::Area::Vm) {
            priority_.vm_seen(status_.vm().running() ? status_.vm().domain_id : -1);
        }
    });
    packages_.set_user_name(manager_settings_.string_value(K::kGuestUser));
    packages_.use_settings(&manager_settings_);
    connect(&manager_settings_, &config::ManagerSettings::changed, this, [this](const QString& key) {
        if (key == K::kGuestUser) {
            packages_.set_user_name(manager_settings_.string_value(K::kGuestUser));
        }
    });
    connect(&status_, &StatusHub::changed, this, [this](StatusHub::Area area) {
        if (area == StatusHub::Area::Vm) {
            packages_.set_online(status_.vm().agent_online());
        }
    });
    connect(&status_, &StatusHub::changed, this, [this](StatusHub::Area area) {
        if (area != StatusHub::Area::Vm || status_.vm().agent_online() == agent_online_) {
            return;
        }
        agent_online_ = status_.vm().agent_online();
        if (agent_online_) {
            one_to_one_.guest_ready();
        }
    });
}

OneToOneDesktop::Guest HostServices::guest_display() {
    const auto now = [](const link::AgentReply& reply) -> std::optional<config::DisplayMode> {
        const config::DisplayMode mode{reply.body.value("width", 0), reply.body.value("height", 0)};
        if (!reply.ok || mode.width <= 0 || mode.height <= 0) {
            return std::nullopt;
        }
        return mode;
    };
    const auto params = [this](const std::optional<config::DisplayMode>& wanted) {
        return OneToOneDesktop::request(wanted, status_.graphics().scale_percent);
    };
    OneToOneDesktop::Guest guest;
    guest.offer = [this](const QString& modes) {
        const config::VmRecord* record = vms_.primary();
        if (record == nullptr || !status_.vm().running()) {
            return false;
        }
        const bool offered = lifecycle_.set_display_modes(record->uuid, modes, nullptr);
        status_.refresh(StatusHub::Area::Graphics);
        return offered;
    };
    guest.resolution = [this, now, params](const std::optional<config::DisplayMode>& wanted,
                                           OneToOneDesktop::Answer done) {
        rpc_.request_async(
            linkproto::cmd::kSetDisplay, params(wanted), this,
            [now, done = std::move(done)](const link::AgentReply& reply) { done(now(reply)); });
    };
    guest.resolution_now = [this, now, params](const std::optional<config::DisplayMode>& wanted) {
        return status_.vm().agent_online()
                   ? now(rpc_.request(linkproto::cmd::kSetDisplay, params(wanted),
                                      kShutdownSwitchTimeout))
                   : std::nullopt;
    };
    return guest;
}

void HostServices::apply_integrations() {
    apps::DesktopLauncher::set_category(manager_settings_.string_value(K::kMenuCategory));
    apps::DesktopLauncher::set_publishing(manager_settings_.bool_value(K::kPublishEntries));
    apps::DesktopLauncher::set_file_associations(
        manager_settings_.bool_value(K::kFileAssociations));
    apps::DesktopLauncher::sync(app_configs_.configs());

    const bool serving = manager_settings_.bool_value(K::kSmbEnabled) && vms_.primary() != nullptr;
    const QString user = manager_settings_.string_value(K::kGuestUser);
    const QString password = manager_settings_.string_value(K::kGuestPassword);
    const QString share =
        platform::GuestSmbShare::share_for_scope(manager_settings_.string_value(K::kShareScope));

    if (serving && manager_settings_.bool_value(K::kBookmarkDolphin)) {
        (void)platform::DolphinPlaces::register_windows_bookmark(user, password, share);
    } else {
        platform::DolphinPlaces::remove_windows_bookmark();
    }
    if (serving && manager_settings_.bool_value(K::kBookmarkGtk)) {
        (void)platform::GtkBookmarks::register_windows_bookmark(user, password, share);
    } else {
        platform::GtkBookmarks::remove_windows_bookmark();
    }
}

bool HostServices::bind_agent(const QUuid& uuid) {
    const auto* record = vms_.find(uuid);
    if (record == nullptr) {
        return false;
    }
    rpc_.set_target(record->vsock_cid, linkproto::kAgentTcpPort);
    return true;
}

bool HostServices::redefine_vm(const config::VmRecord& record) {
    if (!starter().redefine(record, status_.graphics().monitor_refresh_millihz)) {
        return false;
    }
    status_.refresh(StatusHub::Area::Vm);
    return true;
}

GuestStarter HostServices::starter() { return {lifecycle_, settings_, manager_settings_}; }

int HostServices::start_vm(const QUuid& uuid) {
    const auto* record = vms_.find(uuid);
    if (record == nullptr) {
        const bool cold = !lifecycle_.is_running(uuid);
        const int rc = lifecycle_.start(uuid, false);
        if (rc == 0 && cold) {
            status_.boot_started(uuid);
        }
        return rc;
    }
    bool cold = false;
    const int rc = starter().start(*record, status_.graphics().monitor_refresh_millihz, &cold);
    if (cold) {
        status_.refresh(StatusHub::Area::Vm);
    }
    if (rc == 0 && cold) {
        status_.boot_started(uuid);
    }
    return rc;
}

HostServices::~HostServices() {
    one_to_one_.shutdown();
}

bool HostServices::open() {
    if (!settings_.ensure_directories()) {
        LSW_ERROR("could not create LSW data directories");
        return false;
    }
    logging_.start();
    vm_logs_.refresh_links();
    if (libvirt_.open() != 0) {
        LSW_WARN("libvirt unavailable; VM controls disabled");
    }
    return true;
}

}
