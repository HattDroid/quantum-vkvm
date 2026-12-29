/*
 * Quantum vKVM -- mouse and keyboard sharing utility
 * Copyright (C) 2026 Quantum vKVM contributors
 *
 * This package is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * found in the file LICENSE that should have accompanied this file.
 *
 * This package is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

#include "Updater.h"

#include "common/DataDirectories.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMap>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProcess>
#include <QStandardPaths>
#include <QSysInfo>
#include <QUrl>

#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/pem.h>

#if defined(Q_OS_WIN)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#endif

// given by the build (cmake/Version.cmake) when CI wrote build_id
#ifndef QVKVM_BUILD_COMMIT
#define QVKVM_BUILD_COMMIT ""
#endif
#ifndef QVKVM_BUILD_COMMIT_TIME
#define QVKVM_BUILD_COMMIT_TIME 0
#endif

namespace {

const qint64 kMaxFileSize = 512LL * 1024 * 1024;

// Ed25519 signature of data, by the key in res/update-key.pem
bool verifySignature(const QByteArray& data, const QByteArray& signature)
{
    QFile file(QStringLiteral(":/res/update-key.pem"));
    if (!file.open(QIODevice::ReadOnly)) {
        return false;
    }
    const QByteArray pem = file.readAll();
    BIO* bio = BIO_new_mem_buf(pem.constData(), static_cast<int>(pem.size()));
    EVP_PKEY* key = bio ? PEM_read_bio_PUBKEY(bio, nullptr, nullptr, nullptr) : nullptr;
    EVP_MD_CTX* ctx = EVP_MD_CTX_new();
    const bool ok = key && ctx && EVP_PKEY_id(key) == EVP_PKEY_ED25519 &&
        EVP_DigestVerifyInit(ctx, nullptr, nullptr, nullptr, key) == 1 &&
        EVP_DigestVerify(ctx, reinterpret_cast<const unsigned char*>(signature.constData()),
                         static_cast<size_t>(signature.size()),
                         reinterpret_cast<const unsigned char*>(data.constData()),
                         static_cast<size_t>(data.size())) == 1;
    EVP_MD_CTX_free(ctx);
    EVP_PKEY_free(key);
    BIO_free(bio);
    ERR_clear_error();
    return ok;
}

#if defined(Q_OS_WIN)
// through the shell, which asks for administrator rights when the program
// needs them (the installer does: started directly, it just failed)
bool shellRun(const QString& file, const QString& parameters, int show)
{
    const std::wstring f = QDir::toNativeSeparators(file).toStdWString();
    const std::wstring p = parameters.toStdWString();
    SHELLEXECUTEINFOW info = {};
    info.cbSize = sizeof(info);
    info.fMask = SEE_MASK_NOASYNC;
    info.lpFile = f.c_str();
    info.lpParameters = p.c_str();
    info.nShow = show;
    return ShellExecuteExW(&info) != FALSE;
}
#endif

// the end of the name of the release file this install updates with; empty
// when it can't update itself
QString fileSuffix()
{
#if defined(Q_OS_WIN)
    return qvkvm::DataDirectories::portable() ? QStringLiteral("-windows-x64_portable.zip")
                                              : QStringLiteral("-windows-x64.exe");
#elif defined(Q_OS_LINUX)
    // our Debian or Ubuntu package
    if (QSysInfo::currentCpuArchitecture() != QLatin1String("x86_64") ||
        !QFile::exists(QStringLiteral("/var/lib/dpkg/info/qvkvm.list")) ||
        !QCoreApplication::applicationFilePath().startsWith(QLatin1String("/usr/"))) {
        return QString();
    }
    QFile file(QStringLiteral("/etc/os-release"));
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return QString();
    }
    QString id, version, ubuntu, debian;
    for (const QByteArray& raw : file.readAll().split('\n')) {
        const QString line = QString::fromUtf8(raw).trimmed().remove('"');
        if (line.startsWith("ID=")) id = line.mid(3);
        else if (line.startsWith("VERSION_ID=")) version = line.mid(11);
        else if (line.startsWith("UBUNTU_CODENAME=")) ubuntu = line.mid(16);
        else if (line.startsWith("DEBIAN_CODENAME=")) debian = line.mid(16);
    }
    // a system based on Ubuntu or Debian (Linux Mint, LMDE, ...) takes the
    // package of the release it's based on
    if (id != "ubuntu" && id != "debian") {
        static const QMap<QString, QString> based{{"jammy", "ubuntu-22.04"},
                                                  {"noble", "ubuntu-24.04"},
                                                  {"bookworm", "debian-12"},
                                                  {"trixie", "debian-13"}};
        const QString target = based.value(ubuntu.isEmpty() ? debian : ubuntu);
        return target.isEmpty() ? QString() : '-' + target + "-x64.deb";
    }
    return '-' + id + '-' + version + "-x64.deb";
#else
    return QString();
#endif
}

} // namespace

Updater::Updater(QObject* parent) : QObject(parent)
{
    timer_.setSingleShot(true);
    connect(&timer_, &QTimer::timeout, this, [this]() { check(false); });
}

QString Updater::releasePage()
{
    return QStringLiteral("https://github.com/HattDroid/quantum-vkvm/releases/latest");
}

void Updater::start()
{
    if (QString::fromLatin1(QVKVM_BUILD_COMMIT).size() != 40) {
        emit logInfo("update check off: this build was not made by the release workflow");
        return;
    }
    if (!timer_.isActive() && !busy_) {
        timer_.start(60 * 1000);
    }
}

void Updater::stop()
{
    timer_.stop();
    ++run_;
    busy_ = false;
    manual_ = false;
    if (network_) {
        network_->deleteLater();
        network_ = nullptr;
    }
}

void Updater::checkNow()
{
    if (QString::fromLatin1(QVKVM_BUILD_COMMIT).size() != 40) {
        emit checkResult(tr("This build was not made by the release workflow, so it "
                            "can't tell whether a release is newer."));
        return;
    }
    // one going already shows its outcome
    manual_ = true;
    check(true);
}

void Updater::check(bool manual)
{
    timer_.start(24 * 60 * 60 * 1000);
    if (busy_) {
        return;
    }
    busy_ = true;
    manual_ = manual;
    label_.clear();
    file_name_.clear();
    // made for each check and freed after it
    network_ = new QNetworkAccessManager(this);
    fetch("update.json", 64 * 1024, [this](const QByteArray& manifest) {
        fetch("update.json.sig", 1024, [this, manifest](const QByteArray& signature) {
            evaluate(manifest, signature);
        });
    });
}

void Updater::fetch(const QString& name, qint64 limit,
                    std::function<void(const QByteArray&)> then)
{
    QNetworkRequest request{QUrl(releasePage() + "/download/" + name)};
    // GitHub answers with a redirect to its storage
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("QuantumvKVM-updater"));
#if QT_VERSION >= QT_VERSION_CHECK(5, 15, 0)
    request.setTransferTimeout(5 * 60 * 1000);
#endif
    QNetworkReply* reply = network_->get(request);
    const int run = run_;
    connect(reply, &QNetworkReply::finished, this, [this, reply, run, name, limit, then]() {
        reply->deleteLater();
        if (run != run_) {
            return;
        }
        if (reply->error() != QNetworkReply::NoError) {
            done(tr("Could not get %1: %2").arg(name, reply->errorString()), true);
            return;
        }
        const QByteArray data = reply->read(limit + 1);
        if (data.size() > limit) {
            done(tr("%1 is too large.").arg(name), true);
            return;
        }
        then(data);
    });
}

void Updater::evaluate(const QByteArray& manifest, const QByteArray& signature)
{
    if (!verifySignature(manifest, signature)) {
        done(tr("The update information is not signed by the release key, so it was "
                "ignored."), true);
        return;
    }
    const QJsonObject json = QJsonDocument::fromJson(manifest).object();
    const QString commit = json.value("commit").toString();
    if (commit == QLatin1String(QVKVM_BUILD_COMMIT) ||
        static_cast<qint64>(json.value("time").toDouble()) <= QVKVM_BUILD_COMMIT_TIME) {
        done(tr("Quantum vKVM is up to date."));
        return;
    }
    label_ = QString("%1 (%2)").arg(json.value("version").toString(), commit.left(7));

    // the file for this install, by its name and checksum in update.json
    const QString suffix = fileSuffix();
    QString name;
    QByteArray sha256;
    const QJsonObject files = json.value("files").toObject();
    for (auto it = files.begin(); it != files.end(); ++it) {
        if (!suffix.isEmpty() && it.key().endsWith(suffix) && !it.key().contains('/') &&
            !it.key().contains('\\')) {
            name = it.key();
            sha256 = QByteArray::fromHex(it.value().toString().toLatin1());
        }
    }
    if (name.isEmpty() || sha256.size() != 32 || (!manual_ && tried_commit_ == commit)) {
        emit status(link());
        done(tr("Quantum vKVM %1 is available.").arg(label_));
        return;
    }
    // asked once per release while this runs; a check from the menu asks again
    tried_commit_ = commit;
    file_name_ = name;
    file_sha256_ = sha256;
    emit status(link());
    // the question is the answer, no message box first
    manual_ = false;
    done(tr("Quantum vKVM %1 is available.").arg(label_));
    emit installOffered(label_);
}

void Updater::installUpdate()
{
    if (busy_ || file_name_.isEmpty()) {
        return;
    }
    busy_ = true;
    // the user asked for it: what goes wrong is shown
    manual_ = true;
    network_ = new QNetworkAccessManager(this);
    const QString name = file_name_;
    const QByteArray sha256 = file_sha256_;
    emit status(tr("Downloading Quantum vKVM %1...").arg(label_.toHtmlEscaped()));
    fetch(name, kMaxFileSize, [this, name, sha256](const QByteArray& data) {
        if (QCryptographicHash::hash(data, QCryptographicHash::Sha256) != sha256) {
            done(tr("The downloaded %1 is not the released one, so it was not "
                    "installed.").arg(name), true);
            return;
        }
        install(name, data);
    });
}

QString Updater::link() const
{
    return tr("<a href=\"%1\">Quantum vKVM %2 is available</a>")
        .arg(releasePage(), label_.toHtmlEscaped());
}

void Updater::install(const QString& name, const QByteArray& data)
{
    // the user's own folders: on Linux not /tmp, where another user could
    // swap the package before apt installs it as root
#if defined(Q_OS_WIN)
    const QString base = QStandardPaths::writableLocation(QStandardPaths::TempLocation);
#else
    const QString base = QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation);
#endif
    QDir dir(base + "/QuantumvKVM-update");
    dir.removeRecursively();
    QFile file(dir.filePath(name));
    if (!dir.mkpath(".") || !file.open(QIODevice::WriteOnly) ||
        file.write(data) != data.size() || !file.flush()) {
        done(tr("Could not save %1: %2").arg(name, file.errorString()), true);
        return;
    }
    file.close();
    const QString path = file.fileName();
    emit status(tr("Installing Quantum vKVM %1...").arg(label_.toHtmlEscaped()));

#if defined(Q_OS_WIN)
    if (!qvkvm::DataDirectories::portable()) {
        // setup stops Quantum vKVM, shows its progress and starts it again
        if (!shellRun(path, "/SILENT /SUPPRESSMSGBOXES /NORESTART /UPDATE=1", SW_SHOWNORMAL)) {
            done(tr("The installer of Quantum vKVM %1 did not start.").arg(label_), true);
            return;
        }
        done(tr("Installing Quantum vKVM %1. It stops and starts again when done.").arg(label_));
        return;
    }
    // portable: once this has quit, the zip is extracted over its folder
    // (tar.exe, part of Windows 10 and 11) and it starts again
    const QString script = dir.filePath("update.cmd");
    QFile cmd(script);
    const QByteArray text =
        "@echo off\r\n"
        ":wait\r\n"
        "tasklist /fo csv /fi \"PID eq %1\" | find \"\"\"%1\"\"\" >nul && "
        "(ping -n 2 127.0.0.1 >nul & goto wait)\r\n"
        "tar -xf \"%~2\" -C \"%~3\"\r\n"
        "start \"\" \"%~3\\qvkvm.exe\"\r\n";
    if (!cmd.open(QIODevice::WriteOnly) || cmd.write(text) != text.size()) {
        done(tr("Could not save %1: %2").arg(script, cmd.errorString()), true);
        return;
    }
    cmd.close();
    const QString args = QString("/c \"\"%1\" %2 \"%3\" \"%4\"\"")
        .arg(QDir::toNativeSeparators(script))
        .arg(QCoreApplication::applicationPid())
        .arg(QDir::toNativeSeparators(path),
             QDir::toNativeSeparators(QCoreApplication::applicationDirPath()));
    if (!shellRun(QStringLiteral("cmd.exe"), args, SW_HIDE)) {
        done(tr("The update of Quantum vKVM %1 did not start.").arg(label_), true);
        return;
    }
    done(tr("Updating to Quantum vKVM %1. It stops and starts again when done.").arg(label_));
    emit quitForUpdate(false);
#elif defined(Q_OS_LINUX)
    // apt as root, through pkexec, which asks for the password. (pkexec
    // clears the environment: no terminal to answer questions in)
    auto* apt = new QProcess(this);
    apt->setProcessChannelMode(QProcess::MergedChannels);
    const QString label = label_;
    connect(apt, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [this, apt, label](int code, QProcess::ExitStatus exit) {
        apt->deleteLater();
        if (exit == QProcess::NormalExit && code == 0) {
            emit logInfo(QString("update: installed Quantum vKVM %1").arg(label));
            emit quitForUpdate(true);
            return;
        }
        emit status(link());
        emit logError(QString("update: installing Quantum vKVM %1 failed (%2): %3")
                          .arg(label).arg(code)
                          .arg(QString::fromLocal8Bit(apt->readAll()).right(2000)));
    });
    apt->start(QStringLiteral("pkexec"),
               {QStringLiteral("/usr/bin/env"), QStringLiteral("DEBIAN_FRONTEND=noninteractive"),
                QStringLiteral("/usr/bin/apt-get"), QStringLiteral("install"),
                QStringLiteral("-y"), path});
    if (!apt->waitForStarted(5000)) {
        apt->disconnect(this);
        apt->deleteLater();
        done(tr("Could not start pkexec to install %1.").arg(path), true);
        return;
    }
    done(tr("Installing Quantum vKVM %1. It starts again when done.").arg(label_));
#else
    (void) path;
#endif
}

void Updater::done(const QString& text, bool error)
{
    if (error && !label_.isEmpty()) {
        // the release page, to install it by hand
        emit status(link());
    }
    if (error) {
        emit logError("update check: " + text);
    } else {
        emit logInfo("update check: " + text);
    }
    if (manual_) {
        emit checkResult(text);
    }
    manual_ = false;
    busy_ = false;
    if (network_) {
        network_->deleteLater();
        network_ = nullptr;
    }
}
