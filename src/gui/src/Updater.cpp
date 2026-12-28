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

#include <QDir>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProcess>
#include <QRegularExpression>
#include <QSettings>
#include <QStandardPaths>
#include <QStringList>
#include <QUrl>

#include <openssl/bio.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/pem.h>

#include <memory>

// given by the build (cmake/Version.cmake) when CI wrote build_id
#ifndef QVKVM_BUILD_COMMIT
#define QVKVM_BUILD_COMMIT ""
#endif
#ifndef QVKVM_BUILD_COMMIT_TIME
#define QVKVM_BUILD_COMMIT_TIME 0
#endif

namespace {

const char* const kReleasePage = "https://github.com/HattDroid/quantum-vkvm/releases/latest";
const qint64 kMaxManifestSize = 64 * 1024;
const qint64 kMaxSignatureSize = 1024;
const qint64 kMaxInstallerSize = 512LL * 1024 * 1024;
const int kFirstCheckDelay = 60 * 1000;
const int kCheckInterval = 24 * 60 * 60 * 1000;
// the commit whose installer was last started, so a failed or declined
// install is not tried again every day (the link still shows)
const char* const kInstalledCommitKey = "updateInstallerStartedFor";

QNetworkRequest makeRequest(const QString& url)
{
    QNetworkRequest request{QUrl(url)};
    // GitHub answers the download addresses with a redirect to its storage
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
#if QT_VERSION >= QT_VERSION_CHECK(5, 15, 0)
    request.setTransferTimeout(5 * 60 * 1000);
#endif
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("QuantumvKVM-updater"));
    return request;
}

// Ed25519 signature of data, by the key in res/update-key.pem
bool verifySignature(const QByteArray& data, const QByteArray& signature)
{
    QFile file(QStringLiteral(":/res/update-key.pem"));
    if (!file.open(QIODevice::ReadOnly)) {
        return false;
    }
    const QByteArray pem = file.readAll();

    bool ok = false;
    std::unique_ptr<BIO, decltype(&BIO_free)> bio(
        BIO_new_mem_buf(pem.constData(), static_cast<int>(pem.size())), &BIO_free);
    if (bio) {
        std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)> key(
            PEM_read_bio_PUBKEY(bio.get(), nullptr, nullptr, nullptr), &EVP_PKEY_free);
        std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> ctx(EVP_MD_CTX_new(),
                                                                     &EVP_MD_CTX_free);
        ok = key && ctx && EVP_PKEY_id(key.get()) == EVP_PKEY_ED25519 &&
             EVP_DigestVerifyInit(ctx.get(), nullptr, nullptr, nullptr, key.get()) == 1 &&
             EVP_DigestVerify(ctx.get(),
                              reinterpret_cast<const unsigned char*>(signature.constData()),
                              static_cast<size_t>(signature.size()),
                              reinterpret_cast<const unsigned char*>(data.constData()),
                              static_cast<size_t>(data.size())) == 1;
    }
    // leave nothing for the next OpenSSL user to report
    ERR_clear_error();
    return ok;
}

// the installed Windows version replaces itself; a portable copy, or a
// Linux or macOS package, is updated by the user
bool installsItself()
{
#if defined(Q_OS_WIN)
    return !qvkvm::DataDirectories::portable();
#else
    return false;
#endif
}

} // namespace

Updater::Updater(QSettings& settings, QObject* parent) :
    QObject(parent),
    settings_(settings)
{
    timer_.setSingleShot(true);
    connect(&timer_, &QTimer::timeout, this, [this]() { check(false); });
}

QString Updater::releasePage()
{
    return QString::fromLatin1(kReleasePage);
}

bool Updater::knowsItsCommit()
{
    return QString::fromLatin1(QVKVM_BUILD_COMMIT).size() == 40;
}

void Updater::start()
{
    if (!knowsItsCommit()) {
        emit logInfo("update check off: this build was not made by the release workflow");
        return;
    }
    if (!timer_.isActive() && !reply_) {
        timer_.start(kFirstCheckDelay);
    }
}

void Updater::stop()
{
    timer_.stop();
    if (reply_) {
        // nothing more from it, not even its finished signal
        reply_->disconnect(this);
        reply_->abort();
        reply_->deleteLater();
        reply_ = nullptr;
    }
    if (installer_file_.isOpen()) {
        installer_file_.remove();
    }
    if (network_) {
        network_->deleteLater();
        network_ = nullptr;
    }
    manual_ = false;
}

void Updater::checkNow()
{
    if (!knowsItsCommit()) {
        emit checkResult(tr("This build was not made by the release workflow, so it "
                            "can't tell whether a release is newer."));
        return;
    }
    if (reply_) {
        // one is going: its result is shown
        manual_ = true;
        return;
    }
    check(true);
}

void Updater::check(bool manual)
{
    // the next one, whatever happens to this one
    timer_.start(kCheckInterval);
    if (reply_) {
        return;
    }
    manual_ = manual;
    manifest_.clear();
    signature_.clear();
    // made for each check and freed after it: nothing stays loaded in between
    network_ = new QNetworkAccessManager(this);
    get(releasePage() + "/download/update.json", &Updater::manifestDone);
}

void Updater::get(const QString& url, void (Updater::*done)())
{
    reply_ = network_->get(makeRequest(url));
    connect(reply_, &QNetworkReply::finished, this, done);
}

bool Updater::takeReply(QByteArray& data, qint64 limit, const char* what)
{
    QNetworkReply* reply = reply_;
    reply_ = nullptr;
    reply->deleteLater();
    if (reply->error() != QNetworkReply::NoError) {
        // also when the latest release has no update.json yet
        finish(QString("update check: could not get %1: %2").arg(QString::fromLatin1(what), reply->errorString()),
               tr("Could not get the update information: %1").arg(reply->errorString()));
        return false;
    }
    data = reply->read(limit + 1);
    if (data.size() > limit) {
        finish(QString("update check: %1 is too large, ignored").arg(QString::fromLatin1(what)),
               tr("The update information is not valid."));
        return false;
    }
    return true;
}

void Updater::manifestDone()
{
    if (takeReply(manifest_, kMaxManifestSize, "update.json")) {
        get(releasePage() + "/download/update.json.sig", &Updater::signatureDone);
    }
}

void Updater::signatureDone()
{
    if (takeReply(signature_, kMaxSignatureSize, "update.json.sig")) {
        evaluate();
    }
}

void Updater::evaluate()
{
    if (!verifySignature(manifest_, signature_)) {
        finish("update check: update.json is not signed by the release key, ignored",
               tr("The update information is not signed by the release key, so it was "
                  "ignored."), true);
        return;
    }

    const QJsonDocument doc = QJsonDocument::fromJson(manifest_);
    const QJsonObject manifest = doc.object();
    const QString version = manifest.value("version").toString();
    commit_ = manifest.value("commit").toString();
    const auto time = static_cast<qint64>(manifest.value("time").toDouble());
    if (!doc.isObject() || version.isEmpty() || commit_.size() != 40) {
        finish("update check: update.json is not valid, ignored",
               tr("The update information is not valid."), true);
        return;
    }

    if (commit_ == QString::fromLatin1(QVKVM_BUILD_COMMIT) ||
            time <= static_cast<qint64>(QVKVM_BUILD_COMMIT_TIME)) {
        finish("update check: this is the latest release",
               tr("Quantum vKVM is up to date."));
        return;
    }

    label_ = QString("%1 (%2)").arg(version, commit_.left(7));
    emit updateAvailable(label_);

    if (!installsItself()) {
        finish(QString("update check: Quantum vKVM %1 is available at %2")
                   .arg(label_, releasePage()),
               tr("Quantum vKVM %1 is available.").arg(label_));
        return;
    }
    if (settings_.value(kInstalledCommitKey).toString() == commit_) {
        finish(QString("update check: Quantum vKVM %1 is available; its installer was "
                       "already started once, install it from %2").arg(label_, releasePage()),
               tr("Quantum vKVM %1 is available. Its installer was already started once: "
                  "download it from the release page to install it.").arg(label_));
        return;
    }

    // the installer, by the name and checksum in the signed update.json
    static const QRegularExpression safe_name(QStringLiteral("^[A-Za-z0-9._-]+-windows-x64\\.exe$"));
    installer_name_.clear();
    installer_sha256_.clear();
    const QJsonObject files = manifest.value("files").toObject();
    for (auto it = files.begin(); it != files.end(); ++it) {
        if (safe_name.match(it.key()).hasMatch()) {
            installer_name_ = it.key();
            installer_sha256_ = QByteArray::fromHex(it.value().toString().toLatin1());
        }
    }
    if (installer_name_.isEmpty() || installer_sha256_.size() != 32) {
        finish("update check: the release has no Windows installer",
               tr("Quantum vKVM %1 is available.").arg(label_));
        return;
    }

    QDir dir(QStandardPaths::writableLocation(QStandardPaths::TempLocation) +
             "/QuantumvKVM-update");
    // our own folder: what an earlier update left there goes
    dir.removeRecursively();
    if (!dir.mkpath(".")) {
        finish("update check: could not make a folder for the installer", "", true);
        return;
    }
    installer_file_.setFileName(dir.filePath(installer_name_));
    if (!installer_file_.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        finish(QString("update check: could not write %1").arg(installer_file_.fileName()),
               "", true);
        return;
    }
    installer_hash_.reset();
    installer_size_ = 0;
    emit logInfo(QString("update check: downloading %1").arg(installer_name_));
    get(releasePage() + "/download/" + installer_name_, &Updater::installerDone);
    connect(reply_, &QNetworkReply::readyRead, this, &Updater::installerData);
}

void Updater::installerData()
{
    const QByteArray data = reply_->readAll();
    installer_size_ += data.size();
    if (installer_size_ > kMaxInstallerSize) {
        // finished follows, with the abort as its error
        reply_->abort();
        return;
    }
    installer_hash_.addData(data);
    installer_file_.write(data);
}

void Updater::installerDone()
{
    if (reply_->error() == QNetworkReply::NoError) {
        installerData();
    }
    QNetworkReply* reply = reply_;
    reply_ = nullptr;
    reply->deleteLater();

    const bool written = installer_file_.flush() && installer_file_.error() == QFile::NoError;
    installer_file_.close();
    if (reply->error() != QNetworkReply::NoError || !written) {
        installer_file_.remove();
        finish(QString("update check: could not download %1: %2")
                   .arg(installer_name_, written ? reply->errorString() : installer_file_.errorString()),
               tr("Quantum vKVM %1 is available, but its installer could not be downloaded.")
                   .arg(label_), true);
        return;
    }
    if (installer_hash_.result() != installer_sha256_) {
        installer_file_.remove();
        finish(QString("update check: %1 does not match update.json, not run").arg(installer_name_),
               tr("Quantum vKVM %1 is available, but the downloaded installer is not the "
                  "released one, so it was not run.").arg(label_), true);
        return;
    }

    settings_.setValue(kInstalledCommitKey, commit_);
    settings_.sync();
    // /UPDATE=1: the installer starts Quantum vKVM again when it's done
    const QStringList args{"/VERYSILENT", "/SUPPRESSMSGBOXES", "/NORESTART", "/UPDATE=1"};
    if (!QProcess::startDetached(QDir::toNativeSeparators(installer_file_.fileName()), args)) {
        settings_.remove(kInstalledCommitKey);
        finish(QString("update check: could not start %1").arg(installer_file_.fileName()),
               tr("Quantum vKVM %1 is available, but its installer could not be started.")
                   .arg(label_), true);
        return;
    }
    emit installing(label_);
    finish(QString("update check: installing Quantum vKVM %1").arg(label_),
           tr("Installing Quantum vKVM %1. It stops and starts again when done.").arg(label_));
}

void Updater::finish(const QString& log, const QString& message, bool error)
{
    if (error) {
        emit logError(log);
    } else {
        emit logInfo(log);
    }
    if (manual_ && !message.isEmpty()) {
        emit checkResult(message);
    }
    manual_ = false;
    if (network_) {
        network_->deleteLater();
        network_ = nullptr;
    }
}
