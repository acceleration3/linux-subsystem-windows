#include "lsw/host/mcp/tools/package_tools.hpp"

#include "lsw/host/mcp/json_schema.hpp"
#include "lsw/host/mcp/tool_result.hpp"
#include "lsw/host/services/packages_service.hpp"

#include <QMetaObject>
#include <future>
#include <memory>
#include <optional>
#include <utility>

namespace lsw::host::mcp {

namespace {

using nlohmann::json;
using services::PackagesService;
namespace pkg = services::pkg;
using Verb = pkg::Request::Verb;
using Answer = PackageTool::Answer;

QString text(const json& args, const char* key) {
    const auto it = args.find(key);
    return it != args.end() && it->is_string() ? QString::fromStdString(it->get<std::string>())
                                               : QString{};
}

bool flag(const json& args, const char* key) {
    const auto it = args.find(key);
    return it != args.end() && it->is_boolean() && it->get<bool>();
}

QStringList words(const json& args, const char* key) {
    QStringList out;
    const auto it = args.find(key);
    if (it != args.end() && it->is_array()) {
        for (const auto& entry : *it) {
            if (entry.is_string()) {
                out << QString::fromStdString(entry.get<std::string>());
            }
        }
    } else if (it != args.end() && it->is_string()) {
        out << QString::fromStdString(it->get<std::string>());
    }
    return out;
}

const char* failure_word(PackagesService::Failure failure) {
    switch (failure) {
    case PackagesService::Failure::Offline:
        return "offline";
    case PackagesService::Failure::TooOld:
        return "agent_too_old";
    case PackagesService::Failure::NoMatch:
        return "no_match";
    case PackagesService::Failure::Invalid:
        return "invalid";
    case PackagesService::Failure::Agent:
        return "agent";
    case PackagesService::Failure::Unavailable:
        return "catalog_unavailable";
    case PackagesService::Failure::None:
        break;
    }
    return "none";
}

template<typename T>
PackagesService::Done<T> answering(Answer answer, std::function<json(const T&)> body) {
    return [answer = std::move(answer),
            body = std::move(body)](const PackagesService::Reply<T>& reply) {
        if (!reply.ok()) {
            answer(ToolResult::text(
                json{{"error", reply.error.toStdString()}, {"failure", failure_word(reply.failure)}}
                    .dump(2),
                true));
            return;
        }
        answer(ToolResult::json_body(body(reply.value)));
    };
}

PackagesService::Done<QString> job_answer(Answer answer) {
    return answering<QString>(std::move(answer), [](const QString& job) {
        return json{{"job", job.isEmpty() ? json(nullptr) : json(job.toStdString())}};
    });
}

void change(Verb verb, PackagesService& service, const json& args, Answer answer) {
    pkg::Request::CliInput input;
    input.positional = words(args, "ids");
    if (input.positional.isEmpty() && args.contains("id")) {
        input.positional = words(args, "id");
    }
    input.scope = text(args, "scope");
    input.version = text(args, "version");
    input.interactive = flag(args, "interactive");
    input.all = flag(args, "all");
    QString error;
    const auto request = pkg::Request::from_cli(verb, input, &error);
    if (!request) {
        answer(ToolResult::error(error.toStdString()));
        return;
    }
    service.run(*request, job_answer(std::move(answer)));
}

json schema(const json& properties, const std::vector<std::string>& required = {}) {
    return JsonSchema::object(properties, required);
}

json kind(const char* type) {
    return {{"type", type}};
}

json ids_schema() {
    return {{"type", "array"},
            {"items", {{"type", "string"}}},
            {"description", "Package ids, each optionally id@version."}};
}

json scope_schema() {
    return {{"type", "string"}, {"enum", {"user", "machine"}}};
}

}  // namespace

PackageTool::PackageTool(std::string name, std::string description, json schema,
                         PackagesService& service, Handler handler)
    : name_(std::move(name)), description_(std::move(description)), schema_(std::move(schema)),
      service_(service), handler_(std::move(handler)) {}

json PackageTool::call(const json& args) {
    auto promise = std::make_shared<std::promise<json>>();
    auto future = promise->get_future();
    auto settled = std::make_shared<std::atomic<bool>>(false);
    const Answer answer = [promise, settled](json result) {
        if (!settled->exchange(true)) {
            promise->set_value(std::move(result));
        }
    };
    QMetaObject::invokeMethod(
        &service_, [this, args, answer] { handler_(service_, args, answer); },
        Qt::QueuedConnection);
    if (future.wait_for(limit_) != std::future_status::ready) {
        settled->store(true);
        return ToolResult::error("Windows did not answer in time.");
    }
    return future.get();
}

std::vector<std::unique_ptr<PackageTool>> PackageTool::all(PackagesService& service) {
    std::vector<std::unique_ptr<PackageTool>> out;
    const auto add = [&](const char* name, const char* about, json input, Handler handler) {
        out.push_back(std::make_unique<PackageTool>(name, about, std::move(input), service,
                                                    std::move(handler)));
    };
    add("pkg_status",
        "Whether winget works in Windows, its version, its sources and when each was refreshed, "
        "and why not (agent_too_old when LSW in Windows predates Packages). refresh=true "
        "refreshes the sources first (lsw pkg status / lsw pkg sources --refresh).",
        schema({{"refresh", kind("boolean")}}),
        [](PackagesService& s, const json& args, Answer answer) {
            auto done = answering<pkg::Status>(std::move(answer),
                                               [](const pkg::Status& v) { return v.to_json(); });
            flag(args, "refresh") ? s.refresh_sources(done) : s.refresh_status(done);
        });
    add("pkg_search",
        "Searches LSW's catalog of Windows-only apps; all=true also searches all of winget in its "
        "index on this computer, Windows off or not; source=msstore asks Windows for Store apps "
        "(lsw pkg search).",
        schema({{"query", kind("string")},
                {"category", kind("string")},
                {"all", kind("boolean")},
                {"source", kind("string")},
                {"exact", kind("boolean")},
                {"count", kind("integer")}}),
        [](PackagesService& s, const json& args, Answer answer) {
            PackagesService::FindQuery query;
            query.query = text(args, "query");
            query.category = s.catalog().category_of(text(args, "category"));
            query.live = flag(args, "all");
            query.source = text(args, "source");
            query.exact = flag(args, "exact");
            query.count = args.value("count", 50);
            s.find(query, answering<QVector<PackagesService::Found>>(
                              std::move(answer), [](const QVector<PackagesService::Found>& found) {
                                  json out = json::array();
                                  for (const auto& f : found) {
                                      out.push_back(f.to_json());
                                  }
                                  return out;
                              }));
        });
    add("pkg_show",
        "One package's details from its winget manifest, read on this computer, with whether it "
        "is installed when Windows runs (lsw pkg show [--versions]).",
        schema({{"id", kind("string")}, {"source", kind("string")}, {"versions", kind("boolean")}},
               {"id"}),
        [](PackagesService& s, const json& args, Answer answer) {
            s.show(text(args, "id"), text(args, "source"), flag(args, "versions"),
                   answering<pkg::Details>(std::move(answer),
                                           [](const pkg::Details& d) { return d.to_json(); }));
        });
    add("pkg_list",
        "What is installed in Windows (lsw pkg list): shown = managed (default), all, updates, "
        "pinned or not_from_winget.",
        schema({{"shown",
                 {{"type", "string"},
                  {"enum", {"managed", "all", "updates", "pinned", "not_from_winget"}}}}}),
        [](PackagesService& s, const json& args, Answer answer) {
            const QString word = text(args, "shown");
            const auto shown = word == QLatin1String("all")       ? PackagesService::Shown::All
                               : word == QLatin1String("updates") ? PackagesService::Shown::Updates
                               : word == QLatin1String("pinned")  ? PackagesService::Shown::Pinned
                               : word == QLatin1String("not_from_winget")
                                   ? PackagesService::Shown::NotFromWinget
                                   : PackagesService::Shown::Managed;
            s.refresh_installed(answering<QVector<pkg::Installed>>(
                std::move(answer), [&s, shown](const QVector<pkg::Installed>&) {
                    json out = json::array();
                    for (const auto& entry : s.installed_shown(shown)) {
                        out.push_back(entry.to_json());
                    }
                    return out;
                }));
        });
    add("pkg_install",
        "Installs packages as one job in Windows and returns its id at once (lsw pkg install "
        "--detach). A package with an update is updated.",
        schema({{"ids", ids_schema()}, {"scope", scope_schema()}, {"interactive", kind("boolean")}},
               {"ids"}),
        [](PackagesService& s, const json& args, Answer answer) {
            change(Verb::Install, s, args, std::move(answer));
        });
    add("pkg_upgrade",
        "Updates the named packages, or with all=true every one that has an update and is not "
        "pinned (lsw pkg upgrade --detach).",
        schema({{"ids", ids_schema()},
                {"all", kind("boolean")},
                {"scope", scope_schema()},
                {"interactive", kind("boolean")}}),
        [](PackagesService& s, const json& args, Answer answer) {
            change(Verb::Upgrade, s, args, std::move(answer));
        });
    add("pkg_uninstall",
        "Uninstalls packages as one job (lsw pkg uninstall --detach). Refuses LSW's own agent and "
        "drivers.",
        schema({{"ids", ids_schema()}}, {"ids"}),
        [](PackagesService& s, const json& args, Answer answer) {
            change(Verb::Uninstall, s, args, std::move(answer));
        });
    add("pkg_pin",
        "Pins a package (at version, or the installed one) so upgrade all skips it; remove=true "
        "unpins it (lsw pkg pin / unpin).",
        schema({{"id", kind("string")}, {"version", kind("string")}, {"remove", kind("boolean")}},
               {"id"}),
        [](PackagesService& s, const json& args, Answer answer) {
            change(flag(args, "remove") ? Verb::Unpin : Verb::Pin, s, args, std::move(answer));
        });
    add("pkg_jobs",
        "The running jobs and the last finished ones, or one job with job=<id> (lsw pkg jobs).",
        schema({{"job", kind("string")}}), [](PackagesService& s, const json& args, Answer answer) {
            const QString id = text(args, "job");
            if (!id.isEmpty()) {
                s.fetch_job(id, answering<pkg::Job>(std::move(answer),
                                                    [](const pkg::Job& j) { return j.to_json(); }));
                return;
            }
            s.refresh_jobs(
                answering<QVector<pkg::Job>>(std::move(answer), [](const QVector<pkg::Job>& jobs) {
                    json out = json::array();
                    for (const auto& j : jobs) {
                        out.push_back(j.to_json());
                    }
                    return out;
                }));
        });
    add("pkg_job_log",
        "An item's winget output from offset; next_offset continues it (lsw pkg log).",
        schema({{"job", kind("string")}, {"item", kind("integer")}, {"offset", kind("integer")}},
               {"job", "item"}),
        [](PackagesService& s, const json& args, Answer answer) {
            s.job_log(text(args, "job"), args.value("item", 0), args.value("offset", 0),
                      answering<pkg::LogChunk>(std::move(answer), [](const pkg::LogChunk& c) {
                          return json{{"text", c.text.toStdString()},
                                      {"next_offset", c.next_offset},
                                      {"done", c.done}};
                      }));
        });
    add("pkg_cancel", "Cancels one item of a job, or everything not yet done (lsw pkg cancel).",
        schema({{"job", kind("string")}, {"item", kind("integer")}}, {"job"}),
        [](PackagesService& s, const json& args, Answer answer) {
            std::optional<int> item;
            if (args.contains("item") && args["item"].is_number_integer()) {
                item = args["item"].get<int>();
            }
            s.cancel(text(args, "job"), item,
                     answering<bool>(std::move(answer), [](bool) { return json{{"ok", true}}; }));
        });
    add("pkg_retry",
        "Runs a job's failed items again, or the listed items; scope=user is Retry as the user "
        "(lsw pkg retry).",
        schema({{"job", kind("string")},
                {"items", {{"type", "array"}, {"items", {{"type", "integer"}}}}},
                {"scope", scope_schema()}},
               {"job"}),
        [](PackagesService& s, const json& args, Answer answer) {
            QVector<int> items;
            if (args.contains("items") && args["items"].is_array()) {
                for (const auto& item : args["items"]) {
                    if (item.is_number_integer()) {
                        items << item.get<int>();
                    }
                }
            }
            s.retry(text(args, "job"), items, pkg::scope_from(text(args, "scope")),
                    job_answer(std::move(answer)));
        });
    add("pkg_bootstrap", "Installs App Installer, which brings winget (lsw pkg bootstrap).",
        JsonSchema::no_args(), [](PackagesService& s, const json&, Answer answer) {
            s.bootstrap(job_answer(std::move(answer)));
        });
    add("pkg_packs", "Your packs (lsw pkg pack list).", JsonSchema::no_args(),
        [](PackagesService& s, const json&, Answer answer) {
            answer(ToolResult::json_body(PackagesService::packs_json(s.packs().all())));
        });
    add("pkg_pack_apply",
        "Installs whatever of a pack is missing, as one job (lsw pkg pack apply).",
        schema(
            {{"name", kind("string")}, {"scope", scope_schema()}, {"interactive", kind("boolean")}},
            {"name"}),
        [](PackagesService& s, const json& args, Answer answer) {
            s.apply_pack(text(args, "name"),
                         pkg::scope_from(text(args, "scope")).value_or(pkg::Scope::Default),
                         flag(args, "interactive"), job_answer(std::move(answer)));
        });
    add("pkg_catalog",
        "winget's index on this computer, which search, show and browse read with Windows off: "
        "its state, package count, when it was fetched, its cache folder and the logos switch. "
        "refresh=true asks the CDN now (lsw pkg sources --refresh).",
        schema({{"refresh", kind("boolean")}}),
        [](PackagesService& s, const json& args, Answer answer) {
            s.load_catalog(flag(args, "refresh"),
                           answering<PackagesService::CatalogStatus>(
                               std::move(answer), [](const PackagesService::CatalogStatus& c) {
                                   return c.to_json();
                               }));
        });
    add("pkg_browse",
        "Browses all of winget from its index on this computer, a page at a time, by category "
        "(pkg_categories), tag, publisher (the id before its first dot), first letter (A-Z or #) "
        "or a search, sorted by name, publisher or released (released reads each manifest and "
        "takes at most 200 packages) (lsw pkg browse).",
        schema({{"category", kind("string")},
                {"tag", kind("string")},
                {"publisher", kind("string")},
                {"letter", kind("string")},
                {"search", kind("string")},
                {"sort", {{"type", "string"}, {"enum", {"name", "publisher", "released"}}}},
                {"page", kind("integer")},
                {"count", kind("integer")},
                {"variants", kind("boolean")}}),
        [](PackagesService& s, const json& args, Answer answer) {
            PackagesService::BrowseQuery query;
            query.category = text(args, "category");
            query.tag = text(args, "tag");
            query.publisher = text(args, "publisher");
            query.letter = text(args, "letter");
            query.query = text(args, "search");
            const QString sort = text(args, "sort");
            query.sort = sort == QLatin1String("publisher")  ? PackagesService::Sort::Publisher
                         : sort == QLatin1String("released") ? PackagesService::Sort::Released
                                                             : PackagesService::Sort::Name;
            query.page = args.value("page", 1);
            query.page_size = args.value("count", 60);
            query.variants = flag(args, "variants");
            s.browse(query, answering<PackagesService::BrowsePage>(
                                std::move(answer),
                                [](const PackagesService::BrowsePage& p) { return p.to_json(); }));
        });
    const auto counts = [](const QVector<PackagesService::Count>& list) {
        json rows = json::array();
        for (const auto& entry : list) {
            rows.push_back(entry.to_json());
        }
        return rows;
    };
    add("pkg_categories",
        "Browse's categories, made from winget's tags, with their package counts (lsw pkg "
        "categories).",
        JsonSchema::no_args(), [counts](PackagesService& s, const json&, Answer answer) {
            s.categories(answering<QVector<PackagesService::Count>>(std::move(answer), counts));
        });
    add("pkg_publishers",
        "winget's publishers with their package counts, most first, optionally those containing "
        "filter (lsw pkg publishers).",
        schema({{"filter", kind("string")}, {"count", kind("integer")}}),
        [counts](PackagesService& s, const json& args, Answer answer) {
            s.publishers(text(args, "filter"), args.value("count", 50),
                         answering<QVector<PackagesService::Count>>(std::move(answer), counts));
        });
    add("pkg_tags",
        "The tags used most in a category, or in all of winget, spellings that differ only by "
        "dashes counted as one; tags in another script than English's only with all_scripts "
        "(lsw pkg tags).",
        schema({{"category", kind("string")},
                {"count", kind("integer")},
                {"all_scripts", kind("boolean")}}),
        [counts](PackagesService& s, const json& args, Answer answer) {
            s.tags(text(args, "category"), args.value("count", 30), flag(args, "all_scripts"),
                   answering<QVector<PackagesService::Count>>(std::move(answer), counts));
        });
    add("pkg_logo",
        "A package's logo as the manager shows it, base64: the manifest's own icon, else its "
        "site's icon when third-party logos are on; data is null when it has none (lsw pkg "
        "logo).",
        schema({{"id", kind("string")}, {"source", kind("string")}}, {"id"}),
        [](PackagesService& s, const json& args, Answer answer) {
            const QString id = text(args, "id");
            s.logo(id, text(args, "source"),
                   answering<QByteArray>(std::move(answer), [id](const QByteArray& image) {
                       return json{{"id", id.toStdString()},
                                   {"bytes", image.size()},
                                   {"data", image.isEmpty()
                                                ? json(nullptr)
                                                : json(image.toBase64().toStdString())}};
                   }));
        });
    add("pkg_logos",
        "Whether site icons are fetched from Google's favicon service, which tells Google the "
        "sites of the packages looked at; enabled sets it (lsw pkg logos on|off).",
        schema({{"enabled", kind("boolean")}}),
        [](PackagesService& s, const json& args, Answer answer) {
            if (const auto it = args.find("enabled"); it != args.end() && it->is_boolean()) {
                s.set_third_party_logos(it->get<bool>());
            }
            answer(ToolResult::json_body({{"third_party_logos", s.third_party_logos()}}));
        });
    return out;
}

}  // namespace lsw::host::mcp
