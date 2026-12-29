/*
 * Quantum vKVM -- mouse and keyboard sharing utility
 * Copyright (C) 2012-2016 Symless Ltd.
 * Copyright (C) 2005 Chris Schoeneman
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

#include "base/Fwd.h"
#include "base/EventTarget.h"
#include "qvkvm/key_types.h"
#include "qvkvm/mouse_types.h"
#include "qvkvm/protocol_types.h"
#include "qvkvm/IPlatformScreen.h"

#include <map>
#include <set>

namespace qvkvm {

class PrimaryClient;

class InputFilter : public EventTarget {
public:
    // -------------------------------------------------------------------------
    // Input Filter Condition Classes
    // -------------------------------------------------------------------------
    enum EFilterStatus {
        kNoMatch,
        kActivate,
        kDeactivate
    };

    class Condition {
    public:
        Condition();
        virtual ~Condition();

        virtual Condition* clone() const = 0;

        virtual EFilterStatus match(const Event&) = 0;

        virtual void enablePrimary(PrimaryClient*);
        virtual void disablePrimary(PrimaryClient*);
    };

    // KeystrokeCondition
    class KeystrokeCondition : public Condition {
    public:
        KeystrokeCondition(const IPlatformScreen::KeyInfo& info);
        KeystrokeCondition(KeyID key, KeyModifierMask mask);
        ~KeystrokeCondition() override;

        // Condition overrides
        Condition* clone() const override;
        EFilterStatus match(const Event&) override;
        void enablePrimary(PrimaryClient*) override;
        void disablePrimary(PrimaryClient*) override;

    private:
        std::uint32_t m_id;
        KeyID m_key;
        KeyModifierMask m_mask;
    };

    // MouseButtonCondition
    class MouseButtonCondition : public Condition {
    public:
        MouseButtonCondition(const IPlatformScreen::ButtonInfo& info);
        MouseButtonCondition(ButtonID, KeyModifierMask mask);
        ~MouseButtonCondition() override;

        // Condition overrides
        Condition* clone() const override;
        EFilterStatus match(const Event&) override;

    private:
        ButtonID m_button;
        KeyModifierMask m_mask;
    };

    // ScreenConnectedCondition
    class ScreenConnectedCondition : public Condition {
    public:
        ScreenConnectedCondition(const std::string& screen);
        ~ScreenConnectedCondition() override;

        // Condition overrides
        Condition* clone() const override;
        EFilterStatus match(const Event&) override;

    private:
        std::string m_screen;
    };

    // -------------------------------------------------------------------------
    // Input Filter Action Classes
    // -------------------------------------------------------------------------

    class Action {
    public:
        Action();
        virtual    ~Action();

        virtual Action* clone() const = 0;
        virtual std::string format() const = 0;

        virtual void perform(IEventQueue* queue, const Event& event) = 0;
    };

    // LockCursorToScreenAction
    class LockCursorToScreenAction : public Action {
    public:
        enum Mode { kOff, kOn, kToggle };

        LockCursorToScreenAction(Mode = kToggle);

        // Action overrides
        Action* clone() const override;
        std::string format() const override;
        void perform(IEventQueue* queue, const Event& event) override;

    private:
        Mode m_mode;
    };

    // SwitchToScreenAction
    class SwitchToScreenAction : public Action {
    public:
        SwitchToScreenAction(const std::string& screen);

        // Action overrides
        Action* clone() const override;
        std::string format() const override;
        void perform(IEventQueue* queue, const Event& event) override;

    private:
        std::string m_screen;
    };

    // ToggleScreenAction
    class ToggleScreenAction : public Action {
    public:
        // Action overrides
        Action* clone() const override;
        std::string format() const override;
        void perform(IEventQueue* queue, const Event&) override;
    };

    // SwitchInDirectionAction
    class SwitchInDirectionAction : public Action {
    public:
        SwitchInDirectionAction(EDirection);

        // Action overrides
        Action* clone() const override;
        std::string format() const override;
        void perform(IEventQueue* queue, const Event&) override;

    private:
        EDirection m_direction;
    };

    // KeyboardBroadcastAction
    class KeyboardBroadcastAction : public Action {
    public:
        enum Mode { kOff, kOn, kToggle };

        KeyboardBroadcastAction(Mode = kToggle);
        KeyboardBroadcastAction(Mode, const std::set<std::string>& screens);

        // Action overrides
        Action* clone() const override;
        std::string format() const override;
        void perform(IEventQueue* queue, const Event&) override;

    private:
        Mode m_mode;
        std::string m_screens;
    };

    // KeystrokeAction
    class KeystrokeAction : public Action {
    public:
        KeystrokeAction(const IPlatformScreen::KeyInfo& info, bool press);
        ~KeystrokeAction();


        // Action overrides
        Action* clone() const override;
        std::string format() const override;
        void perform(IEventQueue* queue, const Event& event) override;

    protected:
        virtual const char* formatName() const;

    private:
        IPlatformScreen::KeyInfo info_;
        bool m_press;
    };

    // MouseButtonAction -- modifier combinations not implemented yet
    class MouseButtonAction : public Action {
    public:
        MouseButtonAction(const IPlatformScreen::ButtonInfo& info, bool press);
        ~MouseButtonAction();

        // Action overrides
        Action* clone() const override;
        std::string format() const override;
        void perform(IEventQueue* queue, const Event& event) override;

    protected:
        virtual const char* formatName() const;

    private:
        IPlatformScreen::ButtonInfo button_info_;
        bool m_press;
    };

    class Rule {
    public:
        Rule();
        Rule(Condition* adopted);
        Rule(const Rule&);
        ~Rule();

        Rule& operator=(const Rule&);

        // add an action to the rule
        void adoptAction(Action*, bool onActivation);

        // enable/disable
        void enable(PrimaryClient*);
        void disable(PrimaryClient*);

        // event handling
        bool handle_event(IEventQueue* queue, const Event&);

    private:
        void clear();
        void copy(const Rule&);

    private:
        typedef std::vector<Action*> ActionList;

        Condition* m_condition;
        ActionList m_activateActions;
        ActionList m_deactivateActions;
    };

    // -------------------------------------------------------------------------
    // Input Filter Class
    // -------------------------------------------------------------------------
    typedef std::vector<Rule> RuleList;

    InputFilter(IEventQueue* events);
    InputFilter(const InputFilter&);
    virtual ~InputFilter();

#ifdef QVKVM_TEST_ENV
    InputFilter() : m_primaryClient(nullptr) { }
#endif

    InputFilter&        operator=(const InputFilter&);

    void add_rules(const std::vector<Rule>& rules);
    //! replace all rules
    void set_rules(const std::vector<Rule>& rules);

    // enable event filtering using the given primary client.  disable
    // if client is nullptr.
    virtual void setPrimaryClient(PrimaryClient* client);

    const std::vector<Rule>& get_rules() const { return m_ruleList; }

private:
    // event handling
    void handle_event(const Event&);

private:
    RuleList m_ruleList;
    PrimaryClient* m_primaryClient;
    IEventQueue* m_events;
};

} // namespace qvkvm
