#include "lsw/host/provision/debloat/wim_debloater.hpp"
#include "lsw/host/provision/install/install_image.hpp"
#include "lsw/host/provision/install/seven_zip.hpp"
#include "lsw/host/provision/install/wim_edition_lister.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QRandomGenerator>
#include <QTemporaryDir>

#include <cstdio>
#include <wimlib.h>

// Windows media carries its image as one install.wim, one install.esd (solid, LZMS) or an
// install.swm split over several files. Each form is read here from media of two editions: the
// editions are listed, the image is staged, and one edition comes out whole.

namespace {

using namespace lsw::host::provision;

int failures = 0;

void check(bool ok, const QString& what) {
    std::printf("  %s %s\n", ok ? "ok" : "FAIL", qPrintable(what));
    if (!ok) {
        ++failures;
    }
}

bool write_file(const QString& path, const QByteArray& data) {
    QDir().mkpath(QFileInfo(path).path());
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(data) == data.size();
}

enum class Form { Wim, Esd, Split };

const char* name_of(Form form) {
    switch (form) {
    case Form::Wim: return "install.wim";
    case Form::Esd: return "install.esd";
    case Form::Split: return "install.swm in parts";
    }
    return "";
}

// Media with the editions "Home" and "Pro"; only Pro has pro.txt and the payload.
bool make_media(Form form, const QString& root, const QByteArray& payload, QString* iso_out) {
    const QString home = root + QStringLiteral("/home");
    const QString pro = root + QStringLiteral("/pro");
    const QString sources = root + QStringLiteral("/media/sources");
    if (!write_file(home + QStringLiteral("/Windows/home.txt"), "home") ||
        !write_file(pro + QStringLiteral("/Windows/pro.txt"), "pro") ||
        !write_file(pro + QStringLiteral("/Windows/payload.bin"), payload) || !QDir().mkpath(sources)) {
        return false;
    }
    WIMStruct* wim = nullptr;
    const auto compression =
        form == Form::Esd ? WIMLIB_COMPRESSION_TYPE_LZMS : WIMLIB_COMPRESSION_TYPE_LZX;
    if (wimlib_create_new_wim(compression, &wim) != 0) {
        return false;
    }
    bool ok = wimlib_add_image(wim, home.toUtf8().constData(), "Home", nullptr, 0) == 0 &&
              wimlib_add_image(wim, pro.toUtf8().constData(), "Pro", nullptr, 0) == 0;
    const QByteArray whole =
        (form == Form::Split ? root + QStringLiteral("/whole.wim")
                             : sources + (form == Form::Esd ? QStringLiteral("/install.esd")
                                                            : QStringLiteral("/install.wim")))
            .toUtf8();
    ok = ok && wimlib_write(wim, whole.constData(), WIMLIB_ALL_IMAGES,
                            form == Form::Esd ? WIMLIB_WRITE_FLAG_SOLID : 0, 1) == 0;
    wimlib_free(wim);
    if (ok && form == Form::Split) {
        WIMStruct* opened = nullptr;
        ok = wimlib_open_wim(whole.constData(), 0, &opened) == 0 &&
             wimlib_split(opened, (sources + QStringLiteral("/install.swm")).toUtf8().constData(),
                          1024 * 1024, 0) == 0;
        wimlib_free(opened);
    }
    if (!ok) {
        return false;
    }
    // 7z reads an archive whatever its name says: a zip stands in for the ISO.
    *iso_out = root + QStringLiteral("/windows.iso");
    QString error;
    return install::run_seven_zip({QStringLiteral("a"), QStringLiteral("-tzip"), QStringLiteral("-mx0"),
                                   QStringLiteral("-bso0"), QStringLiteral("-bsp0"), *iso_out,
                                   sources},
                                  120000, &error);
}

void read_media(Form form, const QByteArray& payload) {
    const QString form_name = QString::fromLatin1(name_of(form));
    QTemporaryDir root;
    QString iso;
    if (!make_media(form, root.path(), payload, &iso)) {
        check(false, QStringLiteral("%1: the test media was made").arg(form_name));
        return;
    }
    const int parts =
        static_cast<int>(QDir(root.path() + QStringLiteral("/media/sources")).entryList(QDir::Files).size());
    check(form == Form::Split ? parts >= 3 : parts == 1,
          QStringLiteral("%1: the media holds %2 image file(s)").arg(form_name).arg(parts));

    QString error;
    const auto editions = install::WimEditionLister::list(iso, root.path(), &error);
    check(editions.size() == 2 && editions.at(0).name == QLatin1String("Home") &&
              editions.at(1).name == QLatin1String("Pro") && editions.at(1).index == 2,
          QStringLiteral("%1: both editions are listed %2").arg(form_name, error));

    const QString stage = root.path() + QStringLiteral("/stage");
    QDir().mkpath(stage);
    install::StagedInstallImage image;
    const bool staged = install::stage_install_image(iso, stage, &image, &error);
    check(staged && image.is_split() == (form == Form::Split) && image.all_files().size() == parts,
          QStringLiteral("%1: every file of the image is staged %2").arg(form_name, error));
    if (!staged) {
        return;
    }

    const QString single = root.path() + QStringLiteral("/single.wim");
    const bool isolated =
        debloat::WimDebloater::isolate_edition(image.path, image.extra_parts, 2, single, &error);
    check(isolated, QStringLiteral("%1: the second edition is taken out %2").arg(form_name, error));
    if (!isolated) {
        return;
    }
    WIMStruct* wim = nullptr;
    wimlib_wim_info info{};
    const bool opened = wimlib_open_wim(single.toUtf8().constData(), 0, &wim) == 0 &&
                        wimlib_get_wim_info(wim, &info) == 0;
    check(opened && info.image_count == 1 && info.total_parts == 1,
          QStringLiteral("%1: the result is one whole image of one edition").arg(form_name));
    const QString out = root.path() + QStringLiteral("/out");
    QDir().mkpath(out);
    const bool extracted =
        opened && wimlib_extract_image(wim, 1, out.toUtf8().constData(), WIMLIB_EXTRACT_FLAG_NO_ACLS) == 0;
    wimlib_free(wim);
    QFile data(out + QStringLiteral("/Windows/payload.bin"));
    check(extracted && data.open(QIODevice::ReadOnly) && data.readAll() == payload,
          QStringLiteral("%1: its files have their content, also what lay in a later part").arg(form_name));
    check(QFile::exists(out + QStringLiteral("/Windows/pro.txt")) &&
              !QFile::exists(out + QStringLiteral("/Windows/home.txt")),
          QStringLiteral("%1: it is the edition asked for").arg(form_name));
}

}  // namespace

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    std::printf("install_image: Windows media with a whole, a solid and a split image\n");
    if (install::find_seven_zip().isEmpty()) {
        std::printf("  SKIP  7z is not installed\nRESULT PASS 0/0 (skipped)\n");
        return 0;
    }
    // Random bytes do not compress: 4 MiB make a split image of several parts.
    QByteArray payload(4 * 1024 * 1024, Qt::Uninitialized);
    QRandomGenerator generator(20261214);
    generator.fillRange(reinterpret_cast<quint32*>(payload.data()), payload.size() / 4);

    for (const Form form : {Form::Wim, Form::Esd, Form::Split}) {
        read_media(form, payload);
    }
    std::printf("RESULT %s %d failures\n", failures == 0 ? "PASS" : "FAIL", failures);
    return failures == 0 ? 0 : 1;
}
