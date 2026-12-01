#pragma once

#include <QLocale>
#include <QString>
#include <QStringList>
#include <QVector>
#include <cstdint>

namespace lsw::host::services::winget {

// Browse's categories, made from winget's tags. Tags are what publishers typed: duplicates
// (web-browser, webbrowser, Web Browser), other languages (浏览器, navegador) and
// brand words. normalize_tag folds the spelling, and a fixed table maps the folded tag to the
// categories it means; a package sits in every category one of its tags maps to.
struct Category {
    QString key;
    QString label;
};

using CategoryMask = std::uint32_t;

class Categories {
public:
    Categories() = delete;

    [[nodiscard]] static const QVector<Category>& all();

    // The category's index in all(), or -1. Takes the key, the label or its first word, in any
    // case: "browsers", "Office", "audio and music", "Audio".
    [[nodiscard]] static int find(const QString& word);

    // Lower case, trimmed, a leading # dropped, spaces and underscores as -, repeated - folded.
    [[nodiscard]] static QString normalize_tag(const QString& tag);

    // The categories a tag (normalised or not) puts its package in.
    [[nodiscard]] static CategoryMask of_tag(const QString& tag);

    [[nodiscard]] static CategoryMask bit(int index) {
        return index < 0 ? 0 : (CategoryMask{1} << index);
    }

    [[nodiscard]] static QStringList keys_of(CategoryMask mask);

    // Whether a tag is written in the script of locale's language (浏览器 is not, in English):
    // Latin letters, digits and signs read in every language, a language's own letters in it.
    // Tags in other scripts still map to categories and still match a search; front ends only
    // leave them out of what they list.
    [[nodiscard]] static bool readable_in(const QString& tag, const QLocale& locale);
};

}  // namespace lsw::host::services::winget
