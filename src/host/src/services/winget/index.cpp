#include "lsw/host/services/winget/index.hpp"

#include <QAtomicInt>
#include <QDateTime>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QTimeZone>
#include <QVariant>
#include <algorithm>
#include <functional>

namespace lsw::host::services::winget {

namespace {

constexpr int kSchemaMajor = 2;

QString connection_name() {
    static QAtomicInt next{0};
    return QStringLiteral("lsw-winget-index-%1").arg(next.fetchAndAddRelaxed(1));
}

bool same(const QString& a, const QString& b) {
    return a.compare(b, Qt::CaseInsensitive) == 0;
}

QString letter_of(const QString& name) {
    for (const QChar c : name) {
        if (c.isSpace()) {
            continue;
        }
        const QChar upper = c.toUpper();
        return upper >= QLatin1Char('A') && upper <= QLatin1Char('Z') ? QString(upper)
                                                                      : QStringLiteral("#");
    }
    return QStringLiteral("#");
}

// What one word of a query matched in entry, and how well; 0 for nothing.
int score_word(const IndexEntry& entry, const QStringList& tags, const QString& word,
               QString* match) {
    const auto set = [match](const char* what, int score) {
        *match = QString::fromLatin1(what);
        return score;
    };
    if (same(entry.id, word)) {
        return set("id", 100);
    }
    if (same(entry.name, word) || same(entry.title, word)) {
        return set("name", 95);
    }
    if (!entry.moniker.isEmpty() && same(entry.moniker, word)) {
        return set("moniker", 90);
    }
    if (entry.name.startsWith(word, Qt::CaseInsensitive)) {
        return set("name", 70);
    }
    const QStringList parts = entry.id.split(QLatin1Char('.'));
    for (const auto& part : parts) {
        if (same(part, word)) {
            return set("id", 65);
        }
    }
    for (const auto& part : entry.name.split(QLatin1Char(' '), Qt::SkipEmptyParts)) {
        if (part.startsWith(word, Qt::CaseInsensitive)) {
            return set("name", 60);
        }
    }
    if (entry.name.contains(word, Qt::CaseInsensitive)) {
        return set("name", 50);
    }
    if (entry.id.contains(word, Qt::CaseInsensitive)) {
        return set("id", 45);
    }
    if (entry.moniker.contains(word, Qt::CaseInsensitive)) {
        return set("moniker", 40);
    }
    for (const auto& tag : tags) {
        if (same(tag, word)) {
            return set("tag", 30);
        }
    }
    for (const auto& command : entry.commands) {
        if (same(command, word)) {
            return set("command", 30);
        }
    }
    for (const auto& tag : tags) {
        if (tag.contains(word, Qt::CaseInsensitive)) {
            return set("tag", 15);
        }
    }
    return 0;
}

// The word in a name's last parentheses, "de" for "Mozilla Firefox (de)"; empty for none.
QString trailing_word(const QString& name, QString* rest = nullptr) {
    const QString trimmed = name.trimmed();
    if (!trimmed.endsWith(QLatin1Char(')'))) {
        return {};
    }
    const qsizetype open = trimmed.lastIndexOf(QLatin1Char('('));
    if (open <= 0) {
        return {};
    }
    if (rest != nullptr) {
        *rest = trimmed.left(open).trimmed();
    }
    return trimmed.mid(open + 1, trimmed.size() - open - 2).trimmed();
}

bool is_language_tag(const QString& word) {
    static const QRegularExpression pattern(
        QStringLiteral("^[a-z]{2,3}(-([A-Z]{2}|[A-Z][a-z]{3}|[0-9]{3}|[a-z]{4,8}))*$"));
    return pattern.match(word).hasMatch();
}

// x64 and 64-bit are one build, as are x86 and 32-bit.
QString build_key(const QString& word) {
    const QString lower = word.toLower();
    if (lower == QLatin1String("x64") || lower == QLatin1String("64-bit") ||
        lower == QLatin1String("amd64") || lower == QLatin1String("win64")) {
        return QStringLiteral("x64");
    }
    if (lower == QLatin1String("x86") || lower == QLatin1String("32-bit") ||
        lower == QLatin1String("win32")) {
        return QStringLiteral("x86");
    }
    return lower;
}

// Which package of a family without a head leads it: the 64-bit build, else English, else
// an installer before a portable copy.
int lead_rank(const QString& build) {
    static const QStringList order{QStringLiteral("x64"), QStringLiteral("en-us"),
                                   QStringLiteral("msi"), QStringLiteral("exe")};
    const qsizetype at = order.indexOf(build_key(build));
    return at < 0 ? static_cast<int>(order.size()) : static_cast<int>(at);
}

}  // namespace

bool Index::build_word(const QString& word) {
    static const QStringList kinds{
        QStringLiteral("exe"),   QStringLiteral("msi"),    QStringLiteral("msix"),
        QStringLiteral("appx"),  QStringLiteral("portable"), QStringLiteral("zip"),
        QStringLiteral("x64"),   QStringLiteral("x86"),    QStringLiteral("arm64"),
        QStringLiteral("arm"),   QStringLiteral("64-bit"), QStringLiteral("32-bit"),
        QStringLiteral("amd64"), QStringLiteral("win64"),  QStringLiteral("win32")};
    // Short words that look like a language but name an edition or a channel.
    static const QStringList editions{QStringLiteral("dev"), QStringLiteral("pro"),
                                      QStringLiteral("lts"), QStringLiteral("rc"),
                                      QStringLiteral("ce"),  QStringLiteral("ee"),
                                      QStringLiteral("se"),  QStringLiteral("eap")};
    return kinds.contains(word.toLower()) ||
           (is_language_tag(word) && !editions.contains(word));
}

void Index::group_spellings() {
    QVector<int> uses(static_cast<int>(tags_.size()), 0);
    for (const auto& entry : entries_) {
        for (const int tag : entry.tags) {
            ++uses[tag];
        }
    }
    QHash<QString, int> best;
    for (int tag = 0; tag < tags_.size(); ++tag) {
        const QString key = QString(tags_[tag]).remove(QLatin1Char('-'));
        const auto it = best.constFind(key);
        if (it == best.constEnd() || uses[tag] > uses[*it]) {
            best.insert(key, tag);
        }
    }
    spelling_.resize(tags_.size());
    for (int tag = 0; tag < tags_.size(); ++tag) {
        spelling_[tag] = best.value(QString(tags_[tag]).remove(QLatin1Char('-')), tag);
    }
}

void Index::group_builds() {
    struct Candidate {
        int row;
        QString build;
    };
    // Packages whose id ends in a build their name repeats, by the id before that build.
    QHash<QString, QVector<Candidate>> families;
    for (int i = 0; i < entries_.size(); ++i) {
        const IndexEntry& entry = entries_[i];
        const qsizetype dot = entry.id.lastIndexOf(QLatin1Char('.'));
        if (dot <= 0) {
            continue;
        }
        const QString suffix = entry.id.mid(dot + 1);
        const QString word = trailing_word(entry.name);
        if (word.isEmpty() || !build_word(suffix) || !build_word(word) ||
            build_key(suffix) != build_key(word)) {
            continue;
        }
        families[entry.id.left(dot).toLower()].push_back({i, word});
    }
    for (auto it = families.begin(); it != families.end(); ++it) {
        auto& members = it.value();
        int head = by_id_.value(it.key(), -1);
        if (head < 0) {
            // Builds without a package of their own name: the likeliest one leads.
            if (members.size() < 2) {
                continue;
            }
            const auto lead = std::min_element(
                members.begin(), members.end(), [this](const Candidate& a, const Candidate& b) {
                    const int ra = lead_rank(a.build);
                    const int rb = lead_rank(b.build);
                    return ra != rb ? ra < rb
                                    : entries_[a.row].id.compare(entries_[b.row].id,
                                                                 Qt::CaseInsensitive) < 0;
                });
            head = lead->row;
            entries_[head].build = lead->build;
            members.erase(lead);
        } else {
            // The head's name may carry its own build: "Mozilla Firefox (en-US)".
            const QString word = trailing_word(entries_[head].name);
            if (build_word(word)) {
                entries_[head].build = word;
            }
        }
        IndexEntry& lead = entries_[head];
        lead.builds = static_cast<int>(members.size());
        for (const auto& member : members) {
            IndexEntry& variant = entries_[member.row];
            variant.variant = true;
            variant.base = lead.id;
            variant.build = member.build;
        }
    }
    // Any name that ends in its build drops it: "Mozilla Firefox (en-US)" is Mozilla Firefox
    // whether or not the index has its other languages.
    for (auto& entry : entries_) {
        QString rest;
        const QString word = trailing_word(entry.name, &rest);
        if (entry.build.isEmpty() && build_word(word)) {
            entry.build = word;
        }
        entry.title = !entry.build.isEmpty() && !rest.isEmpty() && word == entry.build
                          ? rest
                          : entry.name;
    }
}

std::shared_ptr<const Index> Index::load(const QString& path, QString* error) {
    const auto fail = [error](const QString& why) -> std::shared_ptr<const Index> {
        if (error != nullptr) {
            *error = why;
        }
        return nullptr;
    };
    if (!QFileInfo(path).isFile()) {
        return fail(QStringLiteral("there is no index at %1").arg(path));
    }
    if (!QSqlDatabase::isDriverAvailable(QStringLiteral("QSQLITE"))) {
        return fail(QStringLiteral("Qt's SQLite driver is missing (on Debian and Ubuntu, install "
                                   "libqt6sql6-sqlite)"));
    }
    auto index = std::make_shared<Index>();
    const QString name = connection_name();
    QString why;
    {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), name);
        db.setDatabaseName(path);
        db.setConnectOptions(QStringLiteral("QSQLITE_OPEN_READONLY"));
        const auto run = [&](const QString& sql, const std::function<void(QSqlQuery&)>& row) {
            QSqlQuery query(db);
            query.setForwardOnly(true);
            if (!query.exec(sql)) {
                why = query.lastError().text();
                return false;
            }
            while (query.next()) {
                row(query);
            }
            return true;
        };
        if (!db.open()) {
            why = db.lastError().text();
        } else {
            int major = -1;
            QHash<qint64, int> rows;
            QHash<qint64, int> tag_rows;
            const auto schema_ok = [&] {
                if (major == kSchemaMajor) {
                    return true;
                }
                why = QStringLiteral("the index has schema %1, LSW reads %2")
                          .arg(major)
                          .arg(kSchemaMajor);
                return false;
            };
            const bool ok =
                run(QStringLiteral("SELECT name, value FROM metadata"),
                    [&](QSqlQuery& q) {
                        const QString key = q.value(0).toString();
                        if (key == QLatin1String("majorVersion")) {
                            major = q.value(1).toInt();
                        } else if (key == QLatin1String("lastwritetime")) {
                            index->written_at_ = QDateTime::fromSecsSinceEpoch(
                                                     q.value(1).toLongLong(), QTimeZone::UTC)
                                                     .toString(Qt::ISODate);
                        }
                    }) &&
                schema_ok() &&
                run(QStringLiteral("SELECT rowid, id, name, moniker, latest_version, hash FROM "
                                   "packages"),
                    [&](QSqlQuery& q) {
                        IndexEntry entry;
                        entry.id = q.value(1).toString();
                        entry.name = q.value(2).toString();
                        entry.moniker = q.value(3).toString();
                        entry.version = q.value(4).toString();
                        entry.publisher = entry.id.section(QLatin1Char('.'), 0, 0);
                        entry.hash8 = QString::fromLatin1(q.value(5).toByteArray().toHex().left(8));
                        if (entry.id.isEmpty()) {
                            return;
                        }
                        rows.insert(q.value(0).toLongLong(),
                                    static_cast<int>(index->entries_.size()));
                        index->entries_.push_back(std::move(entry));
                    }) &&
                run(QStringLiteral("SELECT rowid, tag FROM tags2"),
                    [&](QSqlQuery& q) {
                        const QString folded = Categories::normalize_tag(q.value(1).toString());
                        if (folded.isEmpty()) {
                            return;
                        }
                        auto it = index->tag_ids_.constFind(folded);
                        if (it == index->tag_ids_.constEnd()) {
                            it = index->tag_ids_.insert(folded,
                                                        static_cast<int>(index->tags_.size()));
                            index->tags_ << folded;
                        }
                        tag_rows.insert(q.value(0).toLongLong(), *it);
                    }) &&
                run(QStringLiteral("SELECT tag, package FROM tags2_map"), [&](QSqlQuery& q) {
                    const auto row = rows.constFind(q.value(1).toLongLong());
                    const auto tag = tag_rows.constFind(q.value(0).toLongLong());
                    if (row == rows.constEnd() || tag == tag_rows.constEnd()) {
                        return;
                    }
                    IndexEntry& entry = index->entries_[*row];
                    if (!entry.tags.contains(*tag)) {
                        entry.tags.push_back(*tag);
                    }
                });
            // Commands are a nicety for search; an index without them still serves.
            if (ok) {
                QHash<qint64, QString> commands;
                const bool listed =
                    run(QStringLiteral("SELECT rowid, command FROM commands2"), [&](QSqlQuery& q) {
                        commands.insert(q.value(0).toLongLong(), q.value(1).toString());
                    });
                if (listed) {
                    run(QStringLiteral("SELECT command, package FROM commands2_map"),
                        [&](QSqlQuery& q) {
                            const auto row = rows.constFind(q.value(1).toLongLong());
                            const auto command = commands.constFind(q.value(0).toLongLong());
                            if (row != rows.constEnd() && command != commands.constEnd()) {
                                index->entries_[*row].commands << *command;
                            }
                        });
                }
                why.clear();
            } else if (why.isEmpty()) {
                why = QStringLiteral("the index is incomplete");
            }
            if (!ok) {
                index->entries_.clear();
            }
        }
        db.close();
    }
    QSqlDatabase::removeDatabase(name);
    if (index->entries_.isEmpty()) {
        return fail(why.isEmpty() ? QStringLiteral("the index lists no packages") : why);
    }
    for (int i = 0; i < index->entries_.size(); ++i) {
        index->by_id_.insert(index->entries_[i].id.toLower(), i);
    }
    for (auto& entry : index->entries_) {
        for (const int tag : entry.tags) {
            entry.categories |= Categories::of_tag(index->tags_[tag]);
        }
    }
    index->group_spellings();
    index->group_builds();
    std::sort(index->entries_.begin(), index->entries_.end(),
              [](const IndexEntry& a, const IndexEntry& b) {
                  const int by_name = a.title.compare(b.title, Qt::CaseInsensitive);
                  return by_name != 0 ? by_name < 0 : a.id.compare(b.id, Qt::CaseInsensitive) < 0;
              });
    index->by_id_.clear();
    for (int i = 0; i < index->entries_.size(); ++i) {
        index->by_id_.insert(index->entries_[i].id.toLower(), i);
        if (index->entries_[i].variant) {
            index->variants_[index->entries_[i].base.toLower()].push_back(i);
        }
    }
    for (auto& rows : index->variants_) {
        // Installers and architectures first, then the languages.
        std::sort(rows.begin(), rows.end(), [&index](int a, int b) {
            const QString& x = index->entries_[a].build;
            const QString& y = index->entries_[b].build;
            const bool xl = is_language_tag(x);
            const bool yl = is_language_tag(y);
            return xl != yl ? yl : x.compare(y, Qt::CaseInsensitive) < 0;
        });
    }
    return index;
}

const IndexEntry* Index::find(const QString& id) const {
    const auto it = by_id_.constFind(id.toLower());
    return it == by_id_.constEnd() ? nullptr : &entries_[*it];
}

const IndexEntry& Index::head_of(const IndexEntry& entry) const {
    if (!entry.variant) {
        return entry;
    }
    const IndexEntry* head = find(entry.base);
    return head != nullptr ? *head : entry;
}

QVector<const IndexEntry*> Index::family(const IndexEntry& entry) const {
    const IndexEntry& head = head_of(entry);
    QVector<const IndexEntry*> out{&head};
    for (const int row : variants_.value(head.id.toLower())) {
        out.push_back(&entries_[row]);
    }
    return out;
}

QStringList Index::tag_names(const IndexEntry& entry) const {
    QStringList out;
    for (const int tag : entry.tags) {
        out << tags_[tag];
    }
    return out;
}

QVector<Index::Hit> Index::search(const QString& query, bool exact, int count) const {
    const QStringList words = query.trimmed().split(QLatin1Char(' '), Qt::SkipEmptyParts);
    QVector<Hit> hits;
    if (words.isEmpty()) {
        return hits;
    }
    const QString whole = query.trimmed();
    for (const auto& entry : entries_) {
        if (exact) {
            const bool named = same(entry.name, whole) || same(entry.title, whole);
            if (same(entry.id, whole) || named ||
                (!entry.moniker.isEmpty() && same(entry.moniker, whole))) {
                hits.push_back({&entry,
                                same(entry.id, whole) ? QStringLiteral("id")
                                : named               ? QStringLiteral("name")
                                                      : QStringLiteral("moniker"),
                                100});
            }
            continue;
        }
        int total = 0;
        QString first_match;
        const QStringList tags = tag_names(entry);
        bool all = true;
        for (const auto& word : words) {
            QString match;
            const int score = score_word(entry, tags, word, &match);
            if (score == 0) {
                all = false;
                break;
            }
            total += score;
            if (first_match.isEmpty()) {
                first_match = match;
            }
        }
        if (!all) {
            continue;
        }
        if (words.size() > 1 && (same(entry.name, whole) || same(entry.title, whole))) {
            total += 100;
            first_match = QStringLiteral("name");
        }
        hits.push_back({&entry, first_match, total});
    }
    // A build stands for its package, unless the query is the build's own id.
    QHash<const IndexEntry*, int> at;
    QVector<Hit> folded;
    folded.reserve(hits.size());
    for (auto& hit : hits) {
        if (hit.entry->variant && !same(hit.entry->id, whole) && !same(hit.entry->name, whole)) {
            hit.entry = &head_of(*hit.entry);
            hit.score -= 20;
        }
        const auto seen = at.constFind(hit.entry);
        if (seen == at.constEnd()) {
            at.insert(hit.entry, static_cast<int>(folded.size()));
            folded.push_back(hit);
        } else if (hit.score > folded[*seen].score) {
            folded[*seen].score = hit.score;
            folded[*seen].match = hit.match;
        }
    }
    hits = std::move(folded);
    std::stable_sort(hits.begin(), hits.end(),
                     [](const Hit& a, const Hit& b) { return a.score > b.score; });
    if (count > 0 && hits.size() > count) {
        hits.resize(count);
    }
    return hits;
}

bool Index::passes(const IndexEntry& entry, const Filter& filter, int tag) const {
    if (!filter.variants && entry.variant) {
        return false;
    }
    if (filter.category >= 0 && (entry.categories & Categories::bit(filter.category)) == 0) {
        return false;
    }
    if (!filter.tag.isEmpty() &&
        (tag < 0 || std::none_of(entry.tags.begin(), entry.tags.end(),
                                 [this, tag](int t) { return spelling_[t] == tag; }))) {
        return false;
    }
    if (!filter.publisher.isEmpty() && !same(entry.publisher, filter.publisher)) {
        return false;
    }
    return filter.letter.isEmpty() || letter_of(entry.name) == filter.letter.toUpper();
}

int Index::spelling_of(const QString& tag) const {
    const int id = tag_ids_.value(Categories::normalize_tag(tag), -1);
    return id < 0 ? -1 : spelling_[id];
}

QVector<const IndexEntry*> Index::filter(const Filter& filter) const {
    const int tag = filter.tag.isEmpty() ? -1 : spelling_of(filter.tag);
    QVector<const IndexEntry*> out;
    if (!filter.tag.isEmpty() && tag < 0) {
        return out;
    }
    for (const auto& entry : entries_) {
        if (passes(entry, filter, tag)) {
            out.push_back(&entry);
        }
    }
    return out;
}

QVector<int> Index::category_counts() const {
    QVector<int> out(static_cast<int>(Categories::all().size()), 0);
    for (const auto& entry : entries_) {
        if (entry.variant) {
            continue;
        }
        for (int i = 0; i < out.size(); ++i) {
            if ((entry.categories & Categories::bit(i)) != 0) {
                ++out[i];
            }
        }
    }
    return out;
}

QVector<Index::Count> Index::publishers(const QString& needle) const {
    QHash<QString, int> counts;
    QHash<QString, QString> spelled;
    for (const auto& entry : entries_) {
        if (entry.variant ||
            (!needle.isEmpty() && !entry.publisher.contains(needle, Qt::CaseInsensitive))) {
            continue;
        }
        const QString key = entry.publisher.toLower();
        ++counts[key];
        if (!spelled.contains(key)) {
            spelled.insert(key, entry.publisher);
        }
    }
    QVector<Count> out;
    out.reserve(counts.size());
    for (auto it = counts.cbegin(); it != counts.cend(); ++it) {
        out.push_back({spelled.value(it.key()), it.value()});
    }
    std::sort(out.begin(), out.end(), [](const Count& a, const Count& b) {
        return a.count != b.count ? a.count > b.count
                                  : a.name.compare(b.name, Qt::CaseInsensitive) < 0;
    });
    return out;
}

QVector<Index::Count> Index::top_tags(const Filter& filter, int limit) const {
    // Spellings of one tag (web-browser, webbrowser) count once, under the most used one.
    QHash<int, int> counts;
    QVector<int> seen;
    for (const IndexEntry* entry : this->filter(filter)) {
        seen.clear();
        for (const int tag : entry->tags) {
            const int spelling = spelling_[tag];
            if (!seen.contains(spelling)) {
                seen.push_back(spelling);
                ++counts[spelling];
            }
        }
    }
    const int chosen = filter.tag.isEmpty() ? -1 : spelling_of(filter.tag);
    QVector<Count> out;
    for (auto it = counts.cbegin(); it != counts.cend(); ++it) {
        if (it.key() != chosen && it.value() > 1) {
            out.push_back({tags_[it.key()], it.value()});
        }
    }
    std::sort(out.begin(), out.end(), [](const Count& a, const Count& b) {
        return a.count != b.count ? a.count > b.count : a.name < b.name;
    });
    if (limit > 0 && out.size() > limit) {
        out.resize(limit);
    }
    return out;
}

QString Index::publisher_named(const QString& word) const {
    for (const auto& entry : entries_) {
        if (same(entry.publisher, word)) {
            return entry.publisher;
        }
    }
    return {};
}

}  // namespace lsw::host::services::winget
