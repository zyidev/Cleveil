#pragma once

#include <QString>

namespace un {

// 系统共享组件 / 收件箱路径白名单。
// checkInstallLocation=false 用于“安装位置天然在系统目录、但卸载并不删目录”的来源
// （OEM 驱动包在 DriverStore/INF，AppX 在 WindowsApps）。这类来源不能被路径规则误杀，
// 否则驱动包/商店包会全部变成不可卸载。
bool isInventoryWhitelisted(const QString &name,
                            const QString &publisher,
                            const QString &installLocation,
                            const QString &productOrInf = QString(),
                            bool checkInstallLocation = true);

// 驱动包是否为收件箱（非 oem*.inf）——不可作为卸载目标。
bool isInboxDriverInf(const QString &infFileName);

// 设备类是否属于磁盘 / 系统 / 键盘等关键类。空类名不算关键类。
bool isCriticalDriverClass(const QString &className);

// 执行前复核：必须是 %windir%\INF\oemN.inf，且能读到非关键设备类。
// 失败时写出原因。不生成可复制的 pnputil 命令。
bool driverInfRemovable(const QString &infFileName, QString *reason = nullptr);

} // namespace un
