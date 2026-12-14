#include "lsw/host/provision/debloat/debloat_level.hpp"

#include <QString>

#include <cstdio>

namespace {

int failures = 0;

void check(bool ok, const QString& what) {
    std::printf("  %s %s\n", ok ? "ok" : "FAIL", qPrintable(what));
    if (!ok) {
        ++failures;
    }
}

// Directory names of C:\Windows\WinSxS as Windows 11 25H2 (26200) has them.
const char* const kLoadedFromTheStore[] = {
    // comctl32 version 6 and its resources: the property sheet and wizard dialogs are in the .mui,
    // which exists nowhere else. Windows shortens the name of the resources.
    "amd64_microsoft.windows.common-controls_6595b64144ccf1df_6.0.26100.8037_none_3e092faae333b53b",
    "amd64_microsoft.windows.c..-controls.resources_6595b64144ccf1df_6.0.26100.1591_en-us_"
    "541af4fe0fd3faf0",
    "x86_microsoft.windows.c..-controls.resources_6595b64144ccf1df_6.0.26100.1591_en-us_"
    "9bc82bd5245023f6",
    "amd64_microsoft.windows.c..-controls.resources_6595b64144ccf1df_6.0.26100.1591_pt-pt_"
    "5698faee7bf7686b",
    "amd64_microsoft.windows.c..-controls.resources_6595b64144ccf1df_5.82.26100.1591_en-us_"
    "9dfb7c48a6d1f797",
    "amd64_microsoft.windows.isolationautomation_6595b64144ccf1df_1.0.26100.5074_none_"
    "ef991ef911793267",
    "x86_microsoft.windows.i..utomation.proxystub_6595b64144ccf1df_1.0.26100.5074_none_"
    "e0bda70384ff7581",
    "amd64_microsoft.windows.gdiplus_6595b64144ccf1df_1.0.26100.8036_none_7fa2ca73a4c03bc1",
    "amd64_microsoft.vc90.crt_1fc8b3b9a1e18e3b_9.0.30729.9635_none_08e2c157a83ed5da",
    "Manifests",
    "Catalogs",
};

const char* const kStripped[] = {
    "amd64_microsoft-windows-mediaplayer-core_31bf3856ad364e35_10.0.26100.7920_none_"
    "a6f79ebbff472485",
    "amd64_microsoft-windows-printing-spooler-core_31bf3856ad364e35_10.0.26100.7920_none_"
    "71d97ebe71b63006",
    "amd64_system.web_b03f5f7f11d50a3a_10.0.27000.313_none_926af6f415ea19b2",
    "Backup",
    "Temp",
};

}

int main() {
    using namespace lsw::host::provision::debloat;
    std::printf("debloat_plan: what the strip keeps of the component store\n");

    const DebloatPlan maximum{DebloatLevel::Maximum};
    check(maximum.strips_component_store(), QStringLiteral("maximum strips the component store"));
    for (const char* name : kLoadedFromTheStore) {
        check(maximum.keeps_component(QString::fromLatin1(name)),
              QStringLiteral("kept: %1").arg(QLatin1String(name)));
    }
    for (const char* name : kStripped) {
        check(!maximum.keeps_component(QString::fromLatin1(name)),
              QStringLiteral("stripped: %1").arg(QLatin1String(name)));
    }
    check(maximum.keeps_component(QStringLiteral(
              "AMD64_Microsoft.Windows.C..-Controls.Resources_6595B64144CCF1DF_6.0.26100.1591_"
              "en-us_541af4fe0fd3faf0")),
          QStringLiteral("the public key is matched in any case"));
    check(!maximum.keeps_component(QStringLiteral(
              "amd64_6595b64144ccf1df-lookalike_31bf3856ad364e35_10.0.26100.1_none_"
              "0000000000000000")),
          QStringLiteral("a key inside the name is not the assembly's key"));

    for (const DebloatLevel level : {DebloatLevel::None, DebloatLevel::Sane}) {
        const DebloatPlan plan{level};
        check(!plan.strips_component_store(),
              QStringLiteral("%1 leaves the component store alone")
                  .arg(DebloatPlan::to_string(level)));
        check(plan.keeps_component(QString::fromLatin1(kStripped[0])),
              QStringLiteral("%1 keeps every component").arg(DebloatPlan::to_string(level)));
    }

    std::printf("RESULT %s %d failures\n", failures == 0 ? "PASS" : "FAIL", failures);
    return failures == 0 ? 0 : 1;
}
