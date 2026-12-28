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

#pragma once

#include <QByteArray>
#include <QCryptographicHash>
#include <QFile>
#include <QObject>
#include <QString>
#include <QTimer>

class QNetworkAccessManager;
class QNetworkReply;
class QSettings;

// Checks the latest GitHub release. Each release has update.json (its
// version, the commit it was built from, that commit's time and the SHA-256
// of each file), signed with the release key: update.json.sig. A release
// built from another, newer, commit than this build is an update. The
// installed Windows version downloads its installer, checks it against
// update.json and runs it; the others only say an update is available.
class Updater : public QObject
{
    Q_OBJECT

public:
    Updater(QSettings& settings, QObject* parent);

    // checks a minute from now, then once a day
    void start();
    void stop();
    // checks right away; the result comes as checkResult
    void checkNow();

    // the address of the latest release's page
    static QString releasePage();
    // false in a build made outside the release workflow: it can't compare
    static bool knowsItsCommit();

signals:
    void logInfo(const QString& text);
    void logError(const QString& text);
    // a newer release exists; label is its version and commit
    void updateAvailable(const QString& label);
    // the installer was started: it stops and restarts Quantum vKVM
    void installing(const QString& label);
    // the outcome of checkNow, for the user
    void checkResult(const QString& message);

private:
    void check(bool manual);
    void get(const QString& url, void (Updater::*done)());
    bool takeReply(QByteArray& data, qint64 limit, const char* what);
    void manifestDone();
    void signatureDone();
    void evaluate();
    void installerData();
    void installerDone();
    void finish(const QString& log, const QString& message, bool error = false);

    QSettings& settings_;
    QNetworkAccessManager* network_ = nullptr;
    QTimer timer_;
    QNetworkReply* reply_ = nullptr;
    bool manual_ = false;
    QByteArray manifest_;
    QByteArray signature_;
    QString label_;
    QString commit_;
    QString installer_name_;
    QByteArray installer_sha256_;
    QFile installer_file_;
    QCryptographicHash installer_hash_{QCryptographicHash::Sha256};
    qint64 installer_size_ = 0;
};
