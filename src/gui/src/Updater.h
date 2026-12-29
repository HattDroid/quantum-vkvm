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
#include <QObject>
#include <QString>
#include <QTimer>

#include <functional>

class QNetworkAccessManager;

// Checks the latest GitHub release: update.json (version, commit, its time
// and the SHA-256 of each file), signed with the release key in
// update.json.sig. A release from a newer commit is an update. If the user
// wants it, its file for this install is downloaded and checked, then the
// Windows installer or the Debian or Ubuntu package is opened in its
// installer, or a portable copy's files are replaced. Other installs get a
// link to the release.
class Updater : public QObject
{
    Q_OBJECT

public:
    explicit Updater(QObject* parent);

    // checks a minute from now, then once a day
    void start();
    void stop();
    // checks right away; the outcome comes as checkResult
    void checkNow();

    static QString releasePage();

    // downloads and installs the update offered by installOffered
    void installUpdate();

signals:
    void logInfo(const QString& text);
    void logError(const QString& text);
    // what is going on, for the main window; rich text
    void status(const QString& text);
    // the outcome of checkNow
    void checkResult(const QString& text);
    // a newer release can be installed: installUpdate() does it, if the
    // user wants it
    void installOffered(const QString& label);
    // whether installUpdate() can be called now: shows the Install button
    void installable(bool can);
    // the update is in place or is put in place once this quits: quit, and
    // start again if restart is set
    void quitForUpdate(bool restart);

private:
    void check(bool manual);
    void fetch(const QString& name, qint64 limit, std::function<void(const QByteArray&)> done);
    void evaluate(const QByteArray& manifest, const QByteArray& signature);
    void install(const QString& name, const QByteArray& data);
    void done(const QString& text, bool error = false);
    QString link() const;

    QNetworkAccessManager* network_ = nullptr;
    QTimer timer_;
    // a check is going; its number, so a stopped one's replies are ignored
    bool busy_ = false;
    int run_ = 0;
    bool manual_ = false;
    QString label_;
    QString file_name_;
    QByteArray file_sha256_;
    // installed automatically once per run of the program, not every day
    QString tried_commit_;
};
