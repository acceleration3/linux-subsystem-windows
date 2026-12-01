#pragma once

#include "lsw/host/services/winget/categories.hpp"

#include <QHash>
#include <QString>
#include <QStringList>
#include <QVector>
#include <memory>

namespace lsw::host::services::winget {

struct IndexEntry {
    QString id;
    QString name;
    QString moniker;
    QString version;
    // The part of the id before its first dot: winget's ids are Publisher.Package.
    QString publisher;
    // The first eight hex digits of the package's hash: its folder on the CDN.
    QString hash8;
    QVector<int> tags;
    QStringList commands;
    CategoryMask categories = 0;
    // One build of another package: Mozilla.Firefox.de, "Mozilla Firefox (de)", or
    // Google.Chrome.EXE, "Google Chrome (EXE)". Browse counts and lists the package once.
    bool variant = false;
    // For a variant, the id of the package it is a build of; empty for every other package.
    QString base;
    // The build a package is, when its id or name says: "de", "MSIX", "64-bit", or "en-US" for
    // Mozilla.Firefox, "Mozilla Firefox (en-US)". Empty for the rest.
    QString build;
    // The name without its build: "Mozilla Firefox" for "Mozilla Firefox (en-US)"; the name
    // itself for the rest. What Browse, search and the queue show.
    QString title;
    // How many variants the package heads.
    int builds = 0;
};

// winget's source index (Public/index.db of source2.msix, schema 2), read into memory once: the
// packages, their tags, commands and categories, and what Browse and search ask of them.
class Index {
public:
    struct Hit {
        const IndexEntry* entry = nullptr;
        QString match;
        int score = 0;
    };

    struct Filter {
        int category = -1;
        QString tag;
        QString publisher;
        // A letter, or # for names that start with anything else; empty for all.
        QString letter;
        bool variants = false;
    };

    struct Count {
        QString name;
        int count = 0;
    };

    // Reads the database at path. Runs on any thread; empty with why on a bad file.
    [[nodiscard]] static std::shared_ptr<const Index> load(const QString& path,
                                                           QString* error = nullptr);

    [[nodiscard]] int size() const noexcept { return static_cast<int>(entries_.size()); }

    [[nodiscard]] const QVector<IndexEntry>& entries() const noexcept { return entries_; }

    [[nodiscard]] const IndexEntry* find(const QString& id) const;

    [[nodiscard]] const QString& tag_name(int index) const { return tags_[index]; }

    // The package a variant is a build of, else the package itself.
    [[nodiscard]] const IndexEntry& head_of(const IndexEntry& entry) const;

    // A family's packages: its head first, then its variants by build.
    [[nodiscard]] QVector<const IndexEntry*> family(const IndexEntry& entry) const;

    // The build a word in a package's id and name is: a language tag (de, en-US, ca-valencia),
    // an installer kind (EXE, MSI, MSIX, AppX, Portable) or an architecture (x64, 64-bit,
    // arm64). Channels (Beta, Nightly, EAP) are products of their own, not builds.
    [[nodiscard]] static bool build_word(const QString& word);

    [[nodiscard]] QStringList tag_names(const IndexEntry& entry) const;

    // Every word of query must match the id, name, moniker, a tag or a command; the best
    // matches first (exact id or name, then moniker, then a name or id that starts with it).
    // exact keeps only a whole id, name or moniker.
    [[nodiscard]] QVector<Hit> search(const QString& query, bool exact, int count) const;

    [[nodiscard]] QVector<const IndexEntry*> filter(const Filter& filter) const;

    // Packages per category, variants left out, in Categories::all()'s order.
    [[nodiscard]] QVector<int> category_counts() const;

    // Publishers with their package counts, most first, names containing needle.
    [[nodiscard]] QVector<Count> publishers(const QString& needle = {}) const;

    // The tags of the packages filter lets through, most used first, the spellings of one
    // (web-browser, webbrowser) counted once under the most used.
    [[nodiscard]] QVector<Count> top_tags(const Filter& filter, int limit) const;

    // The publisher key as the index spells it (Mozilla for mozilla), empty when unknown.
    [[nodiscard]] QString publisher_named(const QString& word) const;

    [[nodiscard]] const QString& written_at() const noexcept { return written_at_; }

private:
    [[nodiscard]] bool passes(const IndexEntry& entry, const Filter& filter, int tag) const;
    void group_builds();
    void group_spellings();
    // The tag id that stands for all spellings of tag, -1 for a tag no package has.
    [[nodiscard]] int spelling_of(const QString& tag) const;

    QVector<IndexEntry> entries_;
    QStringList tags_;
    QHash<QString, int> by_id_;
    QHash<QString, int> tag_ids_;
    QHash<QString, QVector<int>> variants_;
    // For each tag, the most used tag spelled the same but for its dashes.
    QVector<int> spelling_;
    QString written_at_;
};

}  // namespace lsw::host::services::winget
