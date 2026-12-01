#pragma once

#include <QString>
#include <optional>

namespace lsw::host::platform {
class KvmAccess {
public:
    explicit KvmAccess(QString device = QStringLiteral("/dev/kvm"));

    [[nodiscard]] std::optional<QString> problem() const;

private:
    QString device_;
};

}
