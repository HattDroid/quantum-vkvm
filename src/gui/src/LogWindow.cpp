/*
* Quantum vKVM -- mouse and keyboard sharing utility
* Copyright (C) 2018 Debauchee Open Source Group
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

#include "LogWindow.h"
#include "ui_LogWindow.h"
#include <QDateTime>
#include <QFontDatabase>

#include <QTextDocument>

#define LOGWINDOW_REFRESH_MSECS 100

static const QString s_error_line = QStringLiteral("%1 ERROR: %2\n");
static const QString s_info_line = QStringLiteral("%1 INFO: %2\n");
static const QString s_debug_line = QStringLiteral("%1 DEBUG: %2\n");
static const QString s_text_line = QStringLiteral("%1\n");

static QString getTimeStamp()
{
    QDateTime current = QDateTime::currentDateTime();
    return '[' + current.toString(Qt::ISODate) + ']';
}

LogWindow::LogWindow(QWidget *parent) :
    QDialog(parent),
    ui_{std::make_unique<Ui::LogWindow>()}
{
    // explicitly unset DeleteOnClose so the log window can be show and hidden
    // repeatedly until Quantum vKVM is finished
    setAttribute(Qt::WA_DeleteOnClose, false);
    ui_->setupUi(this);
    // the system's fixed-width font: "Courier" isn't installed everywhere,
    // and its stand-in can be a proportional font
    ui_->m_pLogOutput->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));

    // purge old log entries from the log window once 10,000 lines have been reached.
    // This caps the memory use around 40 to 50MB
    ui_->m_pLogOutput->setMaximumBlockCount(10000);

    // lines are batched and shown at most 100 ms after they arrive
    flush_timer_.setSingleShot(true);
    flush_timer_.setInterval(LOGWINDOW_REFRESH_MSECS);
    connect(&flush_timer_, &QTimer::timeout, this, &LogWindow::flushBuffer);
}

void LogWindow::append(const QString& line)
{
    buffer_.append(line);
    if (!flush_timer_.isActive())
        flush_timer_.start();
}

void LogWindow::startNewInstance()
{
    // put a space between last log output and new instance (the buffer
    // alone is flushed within 100 ms, so check the document too)
    if (!buffer_.isEmpty() || !ui_->m_pLogOutput->document()->isEmpty())
        appendRaw("");
}

void LogWindow::appendInfo(const QString& text)
{
    append(s_info_line.arg(getTimeStamp(), text));
}

void LogWindow::appendDebug(const QString& text)
{
    append(s_debug_line.arg(getTimeStamp(), text));
}

void LogWindow::appendError(const QString& text)
{
    append(s_error_line.arg(getTimeStamp(), text));
}

void LogWindow::appendRaw(const QString& text)
{
    append(s_text_line.arg(text));
}

void LogWindow::flushBuffer()
{
    if (!buffer_.isEmpty()) {
        // Insert the new log content from the buffer.  appendPlainText()
        // starts a new line itself: the buffer's last line end left an empty
        // line between each batch of lines
        if (buffer_.endsWith('\n'))
            buffer_.chop(1);
        ui_->m_pLogOutput->appendPlainText(buffer_);
        buffer_.clear();
    }
}

void LogWindow::on_m_pButtonHide_clicked()
{
    hide();
}

void LogWindow::on_m_pButtonClearLog_clicked()
{
    ui_->m_pLogOutput->clear();
}

LogWindow::~LogWindow() = default;
