// ============================================================================
//  uninstaller.cpp —— 卸载命令拼装与异步执行
// ============================================================================

#include "core/uninstaller.h"
#include "core/inventory/whitelist.h"
#include "core/winutil.h"

#include <QDir>
#include <QFileInfo>
#include <QProcess>
#include <QRegularExpression>   // 从卸载命令里抓产品码 GUID
#include <QTimer>

#include <shellapi.h>      // ShellExecuteExW / SEE_MASK_*
#include <winsvc.h>
#include <msi.h>
#include <string>

#include <winrt/Windows.ApplicationModel.h>
#include <winrt/Windows.Management.Deployment.h>

namespace un {

namespace {

QString quoted(const QString &arg)
{
    if (arg.isEmpty()) return QStringLiteral("\"\"");
    if (arg.contains(QLatin1Char(' '))) {
        QString s = arg;
        s.replace(QLatin1String("\""), QLatin1String("\\\""));
        return QStringLiteral("\"%1\"").arg(s);
    }
    return arg;
}

QString joinCommand(const QString &program, const QStringList &args)
{
    QStringList parts;
    parts << quoted(QDir::toNativeSeparators(program));
    for (const QString &a : args) parts << quoted(a);
    return parts.join(QLatin1Char(' '));
}

} // namespace

// ---------------------------------------------------------------------------
// 命令行拆分：逐个字符扫描，遇到引号切换 inQuotes 状态
// ---------------------------------------------------------------------------
bool Uninstaller::splitCommandLine(const QString &cmdLine, QString *program, QStringList *args)
{
    const QString s = cmdLine.trimmed();
    if (s.isEmpty()) return false;

    QStringList parts;
    QString cur;
    bool inQuotes = false;

    for (int i = 0; i < s.size(); ++i) {
        const QChar c = s.at(i);
        if (c == QLatin1Char('"')) {
            inQuotes = !inQuotes;
            continue;
        }
        if (!inQuotes && (c == QLatin1Char(' ') || c == QLatin1Char('\t'))) {
            if (!cur.isEmpty()) { parts << cur; cur.clear(); }
            continue;
        }
        cur.append(c);
    }
    if (!cur.isEmpty()) parts << cur;
    if (parts.isEmpty()) return false;

    if (program) *program = parts.first();
    if (args)    *args = parts.mid(1);
    return true;
}

bool Uninstaller::likelyNeedsAdmin(const InstalledApp &app)
{
    // msiexec 的静默模式（/qn）必须要有管理员权限才能跑通，
    // 其它安装器一般会自己弹 UAC，不需要我们代劳。
    return app.type == PackageType::Msi || app.uninstallString.contains(
        QStringLiteral("msiexec"), Qt::CaseInsensitive);
}

bool msiProductInstalled(const QString &productCode)
{
    // 直接调用 msi.dll 的导出。不要 LoadLibraryW(L"msi.dll")：
    // 那会先搜索应用程序目录，而 Cleveil 安装在用户可写目录，
    // 攻击者可以放一个同名 DLL 在自提权时执行。
    if (productCode.trimmed().isEmpty()) return false;

    // INSTALLSTATE：5 = 默认已安装，3 = 本地已安装，其余（1 广告 / 2 未安装 / -1 未知）不算
    const INSTALLSTATE state =
        MsiQueryProductStateW(productCode.toStdWString().c_str());
    return state == INSTALLSTATE_DEFAULT || state == INSTALLSTATE_LOCAL;
}

namespace {

enum class Presence { Present, Absent, Unknown };

Presence appxPackagePresence(const QString &fullName)
{
    if (fullName.trimmed().isEmpty()) return Presence::Unknown;

    ensureWinRtApartment();
    try {
        winrt::Windows::Management::Deployment::PackageManager pm;
        auto pkg = pm.FindPackageForUser(L"", fullName.toStdWString());
        if (!pkg) return Presence::Absent;
        return std::wstring(pkg.Id().FullName()).empty() ? Presence::Absent
                                                         : Presence::Present;
    } catch (const winrt::hresult_error &ex) {
        const HRESULT hr = static_cast<HRESULT>(ex.code());
        // 0x80073CF1 = 包未安装；0x80070490 = 找不到元素
        if (hr == static_cast<HRESULT>(0x80073CF1) || hr == static_cast<HRESULT>(0x80070490))
            return Presence::Absent;
        return Presence::Unknown;
    } catch (...) {
        return Presence::Unknown;
    }
}

Presence servicePresence(const QString &serviceName)
{
    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!scm) return Presence::Unknown;

    SC_HANDLE svc = OpenServiceW(scm, serviceName.toStdWString().c_str(),
                                 SERVICE_QUERY_STATUS);
    if (svc) {
        CloseServiceHandle(svc);
        CloseServiceHandle(scm);
        return Presence::Present;
    }
    const DWORD err = GetLastError();
    CloseServiceHandle(scm);
    return err == ERROR_SERVICE_DOES_NOT_EXIST ? Presence::Absent
                                               : Presence::Unknown;
}

Presence oemInfPresence(const QString &infFileName)
{
    const QString name = QFileInfo(infFileName).fileName();
    if (name.isEmpty()) return Presence::Unknown;

    wchar_t winDir[MAX_PATH] = {};
    if (GetWindowsDirectoryW(winDir, MAX_PATH) == 0) return Presence::Unknown;

    const QString path = QDir::toNativeSeparators(
        QString::fromWCharArray(winDir) + QStringLiteral("\\INF\\") + name);
    return QFileInfo::exists(path) ? Presence::Present : Presence::Absent;
}

} // namespace

InstallState appInstallState(const InstalledApp &app)
{
    switch (app.type) {
    case PackageType::Msi: {
        const QString code = app.productCode.trimmed();
        if (!code.isEmpty()) {
            if (msiProductInstalled(code)) return InstallState::Installed;

            // 产品码查不到“已安装”有两种可能：
            //   1) 真的卸载了（真正的 MSI 会返回 ABSENT）；
            //   2) 这个 GUID 根本不是 MSI 产品码（InstallShield 等常用 GUID 键名）。
            // 只要登记项还在，就不能判成功，返回 Unknown 交给用户确认。
            if (!app.registryPath.isEmpty()
                && registryKeyExists(app.registryPath, app.is64View))
                return InstallState::Unknown;
            return InstallState::Removed;
        }
        if (!app.registryPath.isEmpty())
            return registryKeyExists(app.registryPath, app.is64View)
                       ? InstallState::Installed
                       : InstallState::Removed;
        return InstallState::Unknown;
    }

    case PackageType::Store: {
        if (app.productCode.trimmed().isEmpty()) return InstallState::Unknown;
        const Presence p = appxPackagePresence(app.productCode);
        if (p == Presence::Present) return InstallState::Installed;
        if (p == Presence::Absent) return InstallState::Removed;
        return InstallState::Unknown;
    }

    case PackageType::Driver: {
        if (app.productCode.trimmed().isEmpty()) return InstallState::Unknown;
        const Presence p = oemInfPresence(app.productCode);
        if (p == Presence::Present) return InstallState::Installed;
        if (p == Presence::Absent) return InstallState::Removed;
        return InstallState::Unknown;
    }

    case PackageType::Service: {
        if (app.productCode.trimmed().isEmpty()) return InstallState::Unknown;
        const Presence p = servicePresence(app.productCode);
        if (p == Presence::Present) return InstallState::Installed;
        if (p == Presence::Absent) return InstallState::Removed;
        return InstallState::Unknown;
    }

    default:
        // 普通 EXE：卸载登记项是最可靠的依据。
        if (!app.registryPath.isEmpty())
            return registryKeyExists(app.registryPath, app.is64View)
                       ? InstallState::Installed
                       : InstallState::Removed;

        // 安装器文件/便携项没有登记项：目录消失、或只剩一个空壳目录，
        // 才能判定已删除；否则返回 Unknown，交给用户确认。
        {
            const QString loc = expandEnv(app.installLocation.trimmed());
            if (!loc.isEmpty()) {
                QDir dir(loc);
                if (!dir.exists()) return InstallState::Removed;
                if (dir.isEmpty(QDir::AllEntries | QDir::NoDotAndDotDot
                                | QDir::Hidden | QDir::System))
                    return InstallState::Removed;
            }
        }
        return InstallState::Unknown;
    }
}

// ---------------------------------------------------------------------------
// 卸载计划拼装
// ---------------------------------------------------------------------------
UninstallPlan Uninstaller::buildPlan(const InstalledApp &app, bool silent)
{
    UninstallPlan plan;
    plan.silent     = silent;
    plan.needsAdmin = likelyNeedsAdmin(app);

    // 唯一的安全闸门：UI 的 canUninstall() 只是显示层，批量向导、CLI、
    // 管理员双击都必须经过这里。任何白名单/启发式项都不允许构建卸载计划。
    if (app.whitelistBlocked) {
        plan.reason = QStringLiteral("该程序属于系统共享组件或受保护的安装项，已禁止卸载。");
        return plan;
    }
    if (app.heuristic) {
        plan.reason = QStringLiteral("该程序是启发式识别项，没有可信的卸载登记，不能用常规卸载。");
        return plan;
    }

    // 服务不能直接拼 "sc delete"：那会绕过 deleteService() 的受保护服务名单，
    // 也没有 sc qc 备份。服务删除统一走残留清理（LeftoverRemover）。
    if (app.type == PackageType::Service) {
        plan.reason = QStringLiteral("服务不做直接卸载；请用\"扫描残留\"选择服务项"
                                     "（删除前会备份 sc qc），或使用 services.msc。");
        return plan;
    }

    if (app.type == PackageType::Driver) {
        QString why;
        if (!driverInfRemovable(app.productCode, &why)) {
            plan.reason = why;
            return plan;
        }
        const QString pnputil = system32Path(QStringLiteral("pnputil.exe"));
        if (pnputil.isEmpty()) {
            plan.reason = QStringLiteral("无法定位 pnputil.exe");
            return plan;
        }
        plan.program = pnputil;
        plan.arguments << QStringLiteral("/delete-driver")
                       << QFileInfo(app.productCode).fileName()
                       << QStringLiteral("/uninstall");
        plan.needsAdmin = true;
        plan.silent = true;
        plan.valid = true;
        plan.displayCommand = joinCommand(plan.program, plan.arguments);
        return plan;
    }

    // ---------- 商店包：Remove-AppxPackage（走 Windows PowerShell 的绝对路径）----------
    if (app.type == PackageType::Store) {
        const QString fullName = app.productCode.trimmed();
        // 包全名由包名/版本/架构/发布者 ID 组成，只允许字母数字和 . _ -
        // 这样才不会把任意 PowerShell 片段拼进 -Command。
        static const QRegularExpression kPackageFullName(
            QStringLiteral("^[A-Za-z0-9._-]{3,300}$"));
        if (!kPackageFullName.match(fullName).hasMatch()) {
            plan.reason = QStringLiteral("AppX 包全名异常，已拒绝卸载。");
            return plan;
        }
        const QString ps = powershellPath();
        if (ps.isEmpty()) {
            plan.reason = QStringLiteral("找不到 Windows PowerShell，无法卸载商店包。");
            return plan;
        }
        plan.program = ps;
        plan.arguments << QStringLiteral("-NoProfile")
                       << QStringLiteral("-NonInteractive")
                       << QStringLiteral("-Command")
                       << QStringLiteral("Remove-AppxPackage -Package '%1' -ErrorAction Stop -Confirm:$false")
                              .arg(fullName);
        plan.silent = true;
        plan.valid = true;
        plan.displayCommand = joinCommand(plan.program, plan.arguments);
        return plan;
    }

    const QString normalCmd = app.uninstallString.trimmed();
    const QString quietCmd  = app.quietUninstallString.trimmed();

    // ---------- 情况一：MSI 安装包，统一走 msiexec /X{产品码} ----------
    const bool msiLike = app.type == PackageType::Msi
                         || normalCmd.contains(QStringLiteral("msiexec"), Qt::CaseInsensitive)
                         || quietCmd.contains(QStringLiteral("msiexec"), Qt::CaseInsensitive);

    if (msiLike) {
        // 候选产品码：键名里的 GUID + 卸载命令里出现的 GUID
        // （cached uninstaller 的路径形如 C:\Windows\Installer\{GUID}\uninstall.exe，那个 GUID 就是产品码）。
        // 逐个验"是否真的装着"，取第一个命中的；全都不命中说明这条登记项是僵尸项。
        QStringList codes;
        if (!app.productCode.trimmed().isEmpty()) codes << app.productCode.trimmed();

        static const QRegularExpression kGuid(
            QStringLiteral("\\{[0-9A-Fa-f]{8}-[0-9A-Fa-f]{4}-[0-9A-Fa-f]{4}-"
                           "[0-9A-Fa-f]{4}-[0-9A-Fa-f]{12}\\}"));
        for (const QString &cmd : { normalCmd, quietCmd }) {
            auto it = kGuid.globalMatch(cmd);
            while (it.hasNext()) {
                const QString g = it.next().captured(0);
                if (!codes.contains(g)) codes << g;
            }
        }

        QString installedCode;
        for (const QString &c : codes) {
            if (msiProductInstalled(c)) { installedCode = c; break; }
        }

        if (!installedCode.isEmpty()) {
            const QString msiexec = system32Path(QStringLiteral("msiexec.exe"));
            if (msiexec.isEmpty()) {
                plan.reason = QStringLiteral("无法定位 msiexec.exe");
                return plan;
            }
            plan.program = msiexec;
            plan.arguments << QStringLiteral("/X%1").arg(installedCode);
            if (silent) {
                // /qn = 完全无界面，/norestart = 不要自动重启电脑
                plan.arguments << QStringLiteral("/qn") << QStringLiteral("/norestart");
            }
            plan.valid          = true;
            plan.displayCommand = joinCommand(plan.program, plan.arguments);
            return plan;
        }
        // 没有可用产品码 → 落到下面的"用登记项自己的卸载命令"分支
    }

    // ---------- 情况二：程序自带卸载器 ----------
    QString cmd;
    if (silent && !quietCmd.isEmpty())      cmd = quietCmd;       // 有官方静默命令，最优
    else if (!normalCmd.isEmpty())          cmd = normalCmd;
    else if (!quietCmd.isEmpty())           cmd = quietCmd;       // 只有静默命令，当普通卸载用

    if (cmd.isEmpty()) {
        plan.reason = QStringLiteral("该程序没有在注册表中登记卸载命令，只能使用\"强制卸载\"清理。");
        return plan;
    }

    QString program;
    QStringList args;
    if (!splitCommandLine(cmd, &program, &args)) {
        plan.reason = QStringLiteral("卸载命令无法解析：%1").arg(cmd);
        return plan;
    }

    program = expandEnv(unquote(program));

    // 静默模式但没有静默命令：老实告诉用户"这个程序不认静默参数"
    if (silent && quietCmd.isEmpty() && !msiLike) plan.unsupportedSilent = true;

    plan.program        = program;
    plan.arguments      = args;
    plan.valid          = true;
    plan.displayCommand = joinCommand(program, args);
    return plan;
}

// ===========================================================================
//  UninstallRunner —— 异步执行
// ===========================================================================

UninstallRunner::UninstallRunner(QObject *parent)
    : QObject(parent)
{
    m_timer = new QTimer(this);
    m_timer->setInterval(300);
    connect(m_timer, &QTimer::timeout, this, &UninstallRunner::pollElevatedProcess);
}

UninstallRunner::~UninstallRunner()
{
    cleanup();
}

void UninstallRunner::cleanup()
{
    if (m_proc) {
        m_proc->disconnect(this);
        if (m_proc->state() != QProcess::NotRunning)
            m_proc->kill();
        m_proc->deleteLater();
        m_proc = nullptr;
    }
    if (m_timer) m_timer->stop();
    if (m_processHandle) {
        CloseHandle(reinterpret_cast<HANDLE>(m_processHandle));
        m_processHandle = nullptr;
    }
}

void UninstallRunner::run(const UninstallPlan &plan, bool elevate)
{
    cleanup();
    m_finished = false;

    if (!plan.valid) {
        m_finished = true;
        emit finished(false, 0, plan.reason);
        return;
    }

    if (elevate) {
        startElevated(plan);
        return;
    }

    m_proc = new QProcess(this);
    m_proc->setProgram(plan.program);
    m_proc->setArguments(plan.arguments);
    m_proc->setProcessChannelMode(QProcess::MergedChannels);

    connect(m_proc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            this, [this](int code, QProcess::ExitStatus status) {
                Q_UNUSED(status)
                if (m_finished) return;
                m_finished = true;
                // 不要在这个回调里销毁 QProcess：调用方如果正停在 waitFor* 上会踩空对象
                emit finished(true, static_cast<quint32>(code), QString());
            });

    connect(m_proc, &QProcess::errorOccurred, this, [this](QProcess::ProcessError err) {
        // FailedToStart 是"没起来"，要单独报；其它错误（如崩溃）等 finished 信号即可
        if (err == QProcess::FailedToStart) {
            if (m_finished) return;
            m_finished = true;
            const QString reason = m_proc ? m_proc->errorString() : QStringLiteral("未知原因");
            emit finished(false, 0, QStringLiteral("无法启动卸载程序：%1").arg(reason));
        }
    });

    m_proc->start();
}

void UninstallRunner::startElevated(const UninstallPlan &plan)
{
    const std::wstring wprogram = QDir::toNativeSeparators(plan.program).toStdWString();

    QString argLine;
    if (!plan.arguments.isEmpty()) {
        QStringList parts;
        for (const QString &a : plan.arguments) parts << quoted(a);
        argLine = parts.join(QLatin1Char(' '));
    }
    const std::wstring wargs = argLine.toStdWString();

    SHELLEXECUTEINFOW sei{};
    sei.cbSize       = sizeof(sei);
    sei.fMask        = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
    sei.lpVerb       = L"runas";
    sei.lpFile       = wprogram.c_str();
    sei.lpParameters = argLine.isEmpty() ? nullptr : wargs.c_str();
    sei.nShow        = SW_SHOWNORMAL;

    if (!ShellExecuteExW(&sei)) {
        const DWORD code = GetLastError();
        m_finished = true;
        emit finished(false, 0,
                      code == ERROR_CANCELLED
                          ? QStringLiteral("已取消管理员授权")
                          : QStringLiteral("以管理员身份启动失败（错误码 %1）").arg(code));
        return;
    }

    m_processHandle = sei.hProcess;
    if (!m_processHandle) {
        // 拿不到句柄就不能等它结束。报成功会让界面立刻把“还在列表里”判成已卸载。
        m_finished = true;
        emit finished(false, 0,
                      QStringLiteral("卸载程序已提交，但系统没有返回进程句柄，无法确认是否结束"));
        return;
    }

    m_timer->start();   // 改为轮询等待，不阻塞界面
}

void UninstallRunner::pollElevatedProcess()
{
    if (!m_processHandle || m_finished) return;

    // 259 既是 STILL_ACTIVE，也可能是进程真实退出码。必须先等句柄，再读退出码。
    const DWORD wait = WaitForSingleObject(reinterpret_cast<HANDLE>(m_processHandle), 0);
    if (wait == WAIT_TIMEOUT) return;
    if (wait != WAIT_OBJECT_0) {
        m_timer->stop();
        m_finished = true;
        cleanup();
        emit finished(false, 0, QStringLiteral("无法获取卸载进程状态"));
        return;
    }

    DWORD code = 0;
    if (!GetExitCodeProcess(reinterpret_cast<HANDLE>(m_processHandle), &code)) {
        m_timer->stop();
        m_finished = true;
        cleanup();
        emit finished(false, 0, QStringLiteral("无法获取卸载进程状态"));
        return;
    }

    m_timer->stop();
    m_finished = true;
    cleanup();
    emit finished(true, static_cast<quint32>(code), QString());
}

void UninstallRunner::terminate()
{
    // 只发结束请求。finished 由 QProcess 或轮询回调发出，避免在这里同步等待把界面卡死。
    if (m_proc && m_proc->state() != QProcess::NotRunning)
        m_proc->kill();
    if (m_processHandle)
        TerminateProcess(reinterpret_cast<HANDLE>(m_processHandle), 1);
}

// ===========================================================================
//  UninstallVerifier —— 卸载后宽限期核验
// ===========================================================================
UninstallVerifier::UninstallVerifier(QObject *parent)
    : QObject(parent)
    , m_timer(new QTimer(this))
{
    m_timer->setInterval(500);
    connect(m_timer, &QTimer::timeout, this, &UninstallVerifier::poll);
}

void UninstallVerifier::start(const InstalledApp &app, int graceMs)
{
    m_timer->stop();
    m_app = app;
    m_graceMs = qMax(1000, graceMs);
    m_elapsed.start();
    // 第一次查询也放在定时器里，避免在调用方栈内同步发出 verified 造成重入。
    m_timer->start();
}

void UninstallVerifier::stop()
{
    m_timer->stop();
}

bool UninstallVerifier::isRunning() const
{
    return m_timer->isActive();
}

void UninstallVerifier::poll()
{
    const InstallState state = appInstallState(m_app);
    if (state == InstallState::Removed || m_elapsed.elapsed() >= m_graceMs) {
        m_timer->stop();
        emit verified(state);
    }
}

} // namespace un
