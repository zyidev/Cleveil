// ============================================================================
//  uninstalldialog.cpp —— 卸载执行 + 结果核验
// ============================================================================

#include "ui/uninstalldialog.h"
#include "core/winutil.h"

#include <QDateTime>
#include <QDialogButtonBox>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QLabel>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QVBoxLayout>

namespace un {

UninstallDialog::UninstallDialog(const QVector<UninstallTask> &tasks, QWidget *parent)
    : QDialog(parent)
    , m_tasks(tasks)
{
    setWindowTitle(QStringLiteral("卸载"));
    setModal(true);
    resize(620, 420);

    QVBoxLayout *layout = new QVBoxLayout(this);
    layout->setContentsMargins(18, 16, 18, 14);
    layout->setSpacing(10);

    m_currentLabel = new QLabel(this);
    QFont f = m_currentLabel->font();
    f.setPointSize(f.pointSize() + 1);
    f.setBold(true);
    m_currentLabel->setFont(f);

    m_hintLabel = new QLabel(this);
    m_hintLabel->setWordWrap(true);

    m_progress = new QProgressBar(this);
    m_progress->setRange(0, m_tasks.size());
    m_progress->setValue(0);
    m_progress->setTextVisible(true);

    m_log = new QPlainTextEdit(this);
    m_log->setReadOnly(true);
    m_log->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    m_log->setMaximumBlockCount(2000);

    m_buttons = new QDialogButtonBox(this);
    m_cancelButton = m_buttons->addButton(QStringLiteral("停止"),
                                          QDialogButtonBox::RejectRole);
    m_closeButton = m_buttons->addButton(QStringLiteral("关闭"),
                                         QDialogButtonBox::AcceptRole);
    m_closeButton->setEnabled(false);   // 运行/核验期间不允许关掉对话框

    layout->addWidget(m_currentLabel);
    layout->addWidget(m_hintLabel);
    layout->addWidget(m_progress);
    layout->addWidget(m_log, 1);
    layout->addWidget(m_buttons);

    connect(m_buttons, &QDialogButtonBox::rejected, this, &UninstallDialog::onCancelClicked);
    connect(m_buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);

    m_runner = new UninstallRunner(this);
    connect(m_runner, &UninstallRunner::finished,
            this, &UninstallDialog::onRunnerFinished);

    m_verifier = new UninstallVerifier(this);
    connect(m_verifier, &UninstallVerifier::verified,
            this, &UninstallDialog::onVerified);

    // 构造完立即开始跑第一个任务
    QMetaObject::invokeMethod(this, &UninstallDialog::startNext, Qt::QueuedConnection);
}

void UninstallDialog::appendLog(const QString &text)
{
    m_log->appendPlainText(QStringLiteral("[%1] %2")
                               .arg(QDateTime::currentDateTime().toString(
                                        QStringLiteral("HH:mm:ss")), text));
}

void UninstallDialog::startNext()
{
    if (m_cancelled || m_index >= m_tasks.size()) {
        m_verifier->stop();
        m_currentLabel->setText(m_tasks.size() > 1
                                    ? QStringLiteral("批量卸载结束")
                                    : QStringLiteral("卸载结束"));
        m_progress->setValue(m_tasks.size());
        m_cancelButton->setEnabled(false);
        m_closeButton->setEnabled(true);
        QString summary = QStringLiteral("成功 %1 个，未完成 %2 个。")
                              .arg(m_succeededCount)
                              .arg(m_tasks.size() - m_succeededCount);
        if (m_unverifiedCount > 0)
            summary += QStringLiteral("其中 %1 个无法自动核验，请手动确认。")
                           .arg(m_unverifiedCount);
        m_hintLabel->setText(summary);
        return;
    }

    const UninstallTask &task = m_tasks.at(m_index);
    m_closeButton->setEnabled(false);

    m_currentLabel->setText(QStringLiteral("正在卸载：%1").arg(task.app.name));
    m_progress->setValue(m_index);
    m_progress->setFormat(QStringLiteral("%1 / %2").arg(m_index + 1).arg(m_tasks.size()));

    QString hint = QStringLiteral("命令：%1").arg(task.plan.displayCommand);
    if (task.elevate) hint += QStringLiteral("（以管理员身份执行）");
    if (task.plan.unsupportedSilent)
        hint += QStringLiteral("\n该程序没有提供静默参数，将以普通方式弹出卸载界面。");
    m_hintLabel->setText(hint);

    appendLog(QStringLiteral("开始卸载 %1（%2）").arg(task.app.name, task.app.version));
    appendLog(QStringLiteral("执行命令：%1").arg(task.plan.displayCommand));

    m_runner->run(task.plan, task.elevate);
}

void UninstallDialog::onRunnerFinished(bool started, quint32 exitCode, const QString &error)
{
    if (m_index >= m_tasks.size()) return;

    if (m_cancelled) {
        appendLog(QStringLiteral("已停止，剩余任务不再执行"));
        m_index = m_tasks.size();
        startNext();
        return;
    }

    const UninstallTask &task = m_tasks.at(m_index);

    if (!started) {
        appendLog(QStringLiteral("启动失败：%1").arg(error));
        ++m_index;
        QMetaObject::invokeMethod(this, &UninstallDialog::startNext, Qt::QueuedConnection);
        return;
    }

    if (exitCode == 0) {
        appendLog(QStringLiteral("卸载程序正常退出（退出码 0）"));
    } else {
        appendLog(QStringLiteral("卸载程序退出码 %1（非 0 不一定代表失败，继续核验）")
                      .arg(exitCode));
    }

    // 安装器可能把自己复制到临时目录后立刻返回，或把清理交给子进程；
    // 不要在这一刻下结论，交给 UninstallVerifier 在宽限期内轮询。
    m_currentLabel->setText(QStringLiteral("正在核验：%1").arg(task.app.name));
    m_hintLabel->setText(QStringLiteral("正在确认安装记录是否已消失…"));
    appendLog(QStringLiteral("等待安装记录更新…"));
    m_verifier->start(task.app);
}

void UninstallDialog::onVerified(InstallState state)
{
    if (m_index >= m_tasks.size()) return;

    const UninstallTask &task = m_tasks.at(m_index);

    switch (state) {
    case InstallState::Removed:
        ++m_succeededCount;
        m_succeededApps << task.app.name;
        appendLog(QStringLiteral("✔ 已确认卸载：安装记录已消失"));
        break;
    case InstallState::Installed:
        appendLog(QStringLiteral("✖ 安装记录仍在：卸载可能未完成、被取消或被安装器回滚"));
        break;
    case InstallState::Unknown:
        ++m_unverifiedCount;
        appendLog(QStringLiteral("？ 无法自动核验：该条目没有可查询的安装记录，请手动确认是否卸载成功"));
        break;
    }

    ++m_index;
    QMetaObject::invokeMethod(this, &UninstallDialog::startNext, Qt::QueuedConnection);
}

void UninstallDialog::onCancelClicked()
{
    if (m_index >= m_tasks.size()) {
        QDialog::reject();
        return;
    }
    if (m_cancelled) return;
    m_cancelled = true;
    m_cancelButton->setEnabled(false);
    // 强制结束卸载器（尤其是 msiexec）可能把程序留在半安装/半卸载状态。
    // 这里只停止队列：当前项继续跑完并核验，之后不再执行剩余项。
    appendLog(QStringLiteral("已请求停止：当前项会继续执行并核验，完成后不再继续"));
}

void UninstallDialog::reject()
{
    // 运行/核验期间窗口 X 也走这里：转成“停止队列”，不要析构对话框
    // （析构会 kill 正在运行的卸载器）。
    if (m_index < m_tasks.size()) {
        onCancelClicked();
        return;
    }
    QDialog::reject();
}

} // namespace un
