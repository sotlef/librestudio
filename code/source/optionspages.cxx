/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#include "optionspage.hxx"

#include "settings.hxx"

#include <rtl/ustrbuf.hxx>
#include <vcl/svapp.hxx>
#include <vcl/weld/Builder.hxx>
#include <vcl/weld/CheckButton.hxx>
#include <vcl/weld/ComboBox.hxx>
#include <vcl/weld/Container.hxx>
#include <vcl/weld/Entry.hxx>
#include <vcl/weld/Label.hxx>
#include <vcl/weld/SpinButton.hxx>

namespace code
{
OptionsPage::OptionsPage(weld::Container* pHost, const OUString& rUiFile, const OUString& rRootId)
    : m_xBuilder(Application::CreateBuilder(pHost, u"code/ui/"_ustr + rUiFile))
    , m_xRoot(m_xBuilder->weld_container(rRootId))
{
    m_xRoot->hide();
}

OptionsPage::~OptionsPage() = default;

void OptionsPage::Show(bool bShow)
{
    if (bShow)
        m_xRoot->show();
    else
        m_xRoot->hide();
}

OUString OptionsPage::GetStrings(std::initializer_list<OUString> aLabels,
                                 std::initializer_list<OUString> aCheckButtons)
{
    OUStringBuffer aAll;
    for (const OUString& rId : aLabels)
        if (auto xLabel = m_xBuilder->weld_label(rId))
            aAll.append(xLabel->get_label() + " ");
    for (const OUString& rId : aCheckButtons)
        if (auto xCheck = m_xBuilder->weld_check_button(rId))
            aAll.append(xCheck->get_label() + " ");
    // the mnemonic marks are not part of the words
    return aAll.makeStringAndClear().replaceAll("_", "");
}

namespace
{
class EditorFontPage final : public OptionsPage
{
public:
    explicit EditorFontPage(weld::Container* pHost)
        : OptionsPage(pHost, u"optionspage_editorfont.ui"_ustr, u"EditorFontPage"_ustr)
        , m_xFontName(GetBuilder().weld_entry(u"fontname"_ustr))
        , m_xFontSize(GetBuilder().weld_spin_button(u"fontsize"_ustr))
    {
        const VisualSettings aSettings = Settings::GetVisual();
        m_xFontName->set_text(aSettings.aFontName);
        m_xFontSize->set_value(aSettings.nFontSize);
    }

    virtual void Store() override
    {
        VisualSettings aSettings = Settings::GetVisual();
        aSettings.aFontName = m_xFontName->get_text().trim();
        aSettings.nFontSize = static_cast<sal_Int32>(m_xFontSize->get_value());
        Settings::SetVisual(aSettings);
    }

    virtual OUString GetAllStrings() override
    {
        return GetStrings({ u"fontlabel"_ustr, u"fontsizelabel"_ustr }, {});
    }

private:
    std::unique_ptr<weld::Entry> m_xFontName;
    std::unique_ptr<weld::SpinButton> m_xFontSize;
};

class EditorGeneralPage final : public OptionsPage
{
public:
    explicit EditorGeneralPage(weld::Container* pHost)
        : OptionsPage(pHost, u"optionspage_editorgeneral.ui"_ustr, u"EditorGeneralPage"_ustr)
        , m_xTabWidth(GetBuilder().weld_spin_button(u"tabwidth"_ustr))
        , m_xInsertSpaces(GetBuilder().weld_check_button(u"insertspaces"_ustr))
        , m_xAutoIndent(GetBuilder().weld_check_button(u"autoindent"_ustr))
        , m_xIndentAfterBrace(GetBuilder().weld_check_button(u"indentafterbrace"_ustr))
        , m_xLineNumbers(GetBuilder().weld_check_button(u"linenumbers"_ustr))
        , m_xCaretBlink(GetBuilder().weld_check_button(u"caretblink"_ustr))
        , m_xBlinkMs(GetBuilder().weld_spin_button(u"blinkms"_ustr))
    {
        const BehaviorSettings aBehavior = Settings::GetBehavior();
        m_xTabWidth->set_value(aBehavior.nTabWidth);
        m_xInsertSpaces->set_active(aBehavior.bInsertSpaces);
        m_xAutoIndent->set_active(aBehavior.bAutoIndent);
        m_xIndentAfterBrace->set_active(aBehavior.bIndentAfterBrace);
        m_xIndentAfterBrace->set_sensitive(aBehavior.bAutoIndent);
        m_xAutoIndent->connect_toggled(LINK(this, EditorGeneralPage, AutoIndentHdl));
        const VisualSettings aVisual = Settings::GetVisual();
        m_xLineNumbers->set_active(aVisual.bLineNumbers);
        m_xCaretBlink->set_active(aVisual.bCaretBlink);
        m_xBlinkMs->set_value(aVisual.nCaretBlinkMs);
        m_xBlinkMs->set_sensitive(aVisual.bCaretBlink);
        m_xCaretBlink->connect_toggled(LINK(this, EditorGeneralPage, CaretBlinkHdl));
    }

    // the line numbers are drawn, so they are a visual setting: the page
    // writes the two files
    virtual void Store() override
    {
        BehaviorSettings aBehavior = Settings::GetBehavior();
        aBehavior.nTabWidth = static_cast<sal_Int32>(m_xTabWidth->get_value());
        aBehavior.bInsertSpaces = m_xInsertSpaces->get_active();
        aBehavior.bAutoIndent = m_xAutoIndent->get_active();
        aBehavior.bIndentAfterBrace = m_xIndentAfterBrace->get_active();
        Settings::SetBehavior(aBehavior);
        VisualSettings aVisual = Settings::GetVisual();
        aVisual.bLineNumbers = m_xLineNumbers->get_active();
        aVisual.bCaretBlink = m_xCaretBlink->get_active();
        aVisual.nCaretBlinkMs = static_cast<sal_Int32>(m_xBlinkMs->get_value());
        Settings::SetVisual(aVisual);
    }

    virtual OUString GetAllStrings() override
    {
        return GetStrings({ u"tabwidthlabel"_ustr, u"blinkmslabel"_ustr },
                          { u"insertspaces"_ustr, u"autoindent"_ustr, u"indentafterbrace"_ustr,
                            u"linenumbers"_ustr, u"caretblink"_ustr });
    }

private:
    DECL_LINK(AutoIndentHdl, weld::Toggleable&, void);
    DECL_LINK(CaretBlinkHdl, weld::Toggleable&, void);

    std::unique_ptr<weld::SpinButton> m_xTabWidth;
    std::unique_ptr<weld::CheckButton> m_xInsertSpaces;
    std::unique_ptr<weld::CheckButton> m_xAutoIndent;
    std::unique_ptr<weld::CheckButton> m_xIndentAfterBrace;
    std::unique_ptr<weld::CheckButton> m_xLineNumbers;
    std::unique_ptr<weld::CheckButton> m_xCaretBlink;
    std::unique_ptr<weld::SpinButton> m_xBlinkMs;
};

IMPL_LINK_NOARG(EditorGeneralPage, AutoIndentHdl, weld::Toggleable&, void)
{
    m_xIndentAfterBrace->set_sensitive(m_xAutoIndent->get_active());
}

IMPL_LINK_NOARG(EditorGeneralPage, CaretBlinkHdl, weld::Toggleable&, void)
{
    m_xBlinkMs->set_sensitive(m_xCaretBlink->get_active());
}

class EnvironmentPage final : public OptionsPage
{
public:
    explicit EnvironmentPage(weld::Container* pHost)
        : OptionsPage(pHost, u"optionspage_environment.ui"_ustr, u"EnvironmentPage"_ustr)
        , m_xRecent(GetBuilder().weld_spin_button(u"recentcount"_ustr))
        , m_xOnStartup(GetBuilder().weld_combo_box(u"onstartup"_ustr))
    {
        const BehaviorSettings aSettings = Settings::GetBehavior();
        m_xRecent->set_value(aSettings.nRecentProjects);
        // in the order of BehaviorSettings::StartupMode
        m_xOnStartup->append_text(u"Start window"_ustr);
        m_xOnStartup->append_text(u"Most recent solution"_ustr);
        m_xOnStartup->append_text(u"Empty environment"_ustr);
        m_xOnStartup->set_active(aSettings.nOnStartup);
    }

    virtual void Store() override
    {
        BehaviorSettings aSettings = Settings::GetBehavior();
        aSettings.nRecentProjects = static_cast<sal_Int32>(m_xRecent->get_value());
        if (m_xOnStartup->get_active() >= 0)
            aSettings.nOnStartup = m_xOnStartup->get_active();
        Settings::SetBehavior(aSettings);
    }

    virtual OUString GetAllStrings() override
    {
        return GetStrings({ u"recentcountlabel"_ustr, u"onstartuplabel"_ustr }, {})
               + " Start window Most recent solution Empty environment";
    }

private:
    std::unique_ptr<weld::SpinButton> m_xRecent;
    std::unique_ptr<weld::ComboBox> m_xOnStartup;
};

class TabsPage final : public OptionsPage
{
public:
    explicit TabsPage(weld::Container* pHost)
        : OptionsPage(pHost, u"optionspage_tabs.ui"_ustr, u"TabsPage"_ustr)
        , m_xIndicator(GetBuilder().weld_combo_box(u"dirtyindicator"_ustr))
    {
        // in the order of VisualSettings::DirtyIndicator
        m_xIndicator->append_text(u"Default (*)"_ustr);
        m_xIndicator->append_text(u"Dot (\u25CF)"_ustr);
        m_xIndicator->set_active(Settings::GetVisual().nDirtyIndicator);
    }

    virtual void Store() override
    {
        if (m_xIndicator->get_active() < 0)
            return;
        VisualSettings aSettings = Settings::GetVisual();
        aSettings.nDirtyIndicator = m_xIndicator->get_active();
        Settings::SetVisual(aSettings);
    }

    virtual OUString GetAllStrings() override
    {
        return GetStrings({ u"dirtyindicatorlabel"_ustr }, {}) + " Default Dot";
    }

private:
    std::unique_ptr<weld::ComboBox> m_xIndicator;
};

class ProjectsPage final : public OptionsPage
{
public:
    explicit ProjectsPage(weld::Container* pHost)
        : OptionsPage(pHost, u"optionspage_projects.ui"_ustr, u"ProjectsPage"_ustr)
        , m_xSave(GetBuilder().weld_check_button(u"savebeforebuild"_ustr))
    {
        m_xSave->set_active(Settings::GetBehavior().bSaveBeforeBuild);
    }

    virtual void Store() override
    {
        BehaviorSettings aSettings = Settings::GetBehavior();
        aSettings.bSaveBeforeBuild = m_xSave->get_active();
        Settings::SetBehavior(aSettings);
    }

    virtual OUString GetAllStrings() override { return GetStrings({}, { u"savebeforebuild"_ustr }); }

private:
    std::unique_ptr<weld::CheckButton> m_xSave;
};

class SourceControlPage final : public OptionsPage
{
public:
    explicit SourceControlPage(weld::Container* pHost)
        : OptionsPage(pHost, u"optionspage_sourcecontrol.ui"_ustr, u"SourceControlPage"_ustr)
        , m_xConfirm(GetBuilder().weld_check_button(u"confirmdiscard"_ustr))
    {
        m_xConfirm->set_active(Settings::GetBehavior().bConfirmDiscard);
    }

    virtual void Store() override
    {
        BehaviorSettings aSettings = Settings::GetBehavior();
        aSettings.bConfirmDiscard = m_xConfirm->get_active();
        Settings::SetBehavior(aSettings);
    }

    virtual OUString GetAllStrings() override { return GetStrings({}, { u"confirmdiscard"_ustr }); }

private:
    std::unique_ptr<weld::CheckButton> m_xConfirm;
};

template <class Page> std::unique_ptr<OptionsPage> Make(weld::Container* pHost)
{
    return std::make_unique<Page>(pHost);
}

// The tree as it will grow; each new page is one line here.  Planned, not
// there yet (a heading without a page would be empty):
//   Environment > Fonts and Colors (UI font, editor colours), Keyboard,
//                 Startup (open the last solution)
//   Projects and Solutions > CMake (default generator, build directory),
//                 Build and Run (parallel jobs, warnings as errors)
//   Text Editor > Languages (per-language tabs), Formatting, IntelliSense
//   Debugging > General (break on entry, source paths), Symbols
//   Source Control > Git (author, pull/push behaviour)
//   Find and Replace, Terminal, Network and Proxy
const OptionsPageInfo aPages[] = {
    { "environment", "", "Environment", nullptr },
    { "environment.general", "environment", "General", &Make<EnvironmentPage> },
    { "environment.tabs", "environment", "Tabs and Windows", &Make<TabsPage> },
    { "projects", "", "Projects and Solutions", nullptr },
    { "projects.build", "projects", "Build and Run", &Make<ProjectsPage> },
    { "sourcecontrol", "", "Source Control", nullptr },
    { "sourcecontrol.general", "sourcecontrol", "General", &Make<SourceControlPage> },
    { "editor", "", "Text Editor", nullptr },
    { "editor.general", "editor", "General", &Make<EditorGeneralPage> },
    { "editor.font", "editor", "Font", &Make<EditorFontPage> },
};
}

std::span<const OptionsPageInfo> GetOptionsPages() { return aPages; }
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab: */
