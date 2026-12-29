/*
 * Quantum vKVM -- mouse and keyboard sharing utility
 * Copyright (C) 2012-2016 Symless Ltd.
 * Copyright (C) 2008 Volker Lanz (vl@fidra.de)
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

#include <QPushButton>

#include "KeySequence.h"

class KeySequenceWidget : public QPushButton
{
    Q_OBJECT

    public:
        KeySequenceWidget(QWidget* parent, const KeySequence& seq = KeySequence());

    Q_SIGNALS:
        void keySequenceChanged();

    public:
        const KeySequence& keySequence() const { return m_KeySequence; }
        const KeySequence& backupSequence() const { return m_BackupSequence; }
        void setKeySequence(const KeySequence& seq);

        bool valid() const { return keySequence().valid(); }

    protected:
        void mousePressEvent(QMouseEvent*) override;
        void keyPressEvent(QKeyEvent*) override;
        bool event(QEvent* event) override;
        void updateOutput();
        void startRecording();
        void stopRecording();

    private:
        enum Status { Stopped, Recording };
        void setStatus(Status s) { m_Status = s; }
        Status status() const { return m_Status; }

    private:
        KeySequence m_KeySequence;
        KeySequence m_BackupSequence;
        Status m_Status;
};
