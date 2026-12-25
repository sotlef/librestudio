/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#include "optionspages.hxx"

#include "settings.hxx" // code/source: where these choices are kept

#include <o3tl/string_view.hxx>
#include <svtools/ctrltool.hxx> // FontList: the families the system has
#include <vcl/metric.hxx>
#include <vcl/svapp.hxx>
#include <vcl/vclenum.hxx>
#include <vcl/weld/Builder.hxx>
#include <vcl/weld/CheckButton.hxx>
#include <vcl/weld/ComboBox.hxx>
#include <vcl/weld/Container.hxx>
#include <vcl/weld/SpinButton.hxx>

#include <algorithm>
#include <memory>
#include <vector>

namespace scribe
{
namespace
{
using code::BehaviorSettings;
using code::OptionsPage;
using code::OptionsPageInfo;
using code::VisualSettings;
// an alias, not a using-declaration: Settings is a namespace of functions, and a
// using-declaration cannot name one
namespace Settings = code::Settings;

/// The families the system has, each named once, in the order a user looks for a
/// name in.  FontList gives them in vcl's own order, which is the font
/// configuration's rather than the alphabet's, so this sorts them -- and compares
/// ignoring case, because "Courier New" and "courier new" are one family to look
/// for and two to a plain string compare.
std::vector<OUString> FontFamilies()
{
    FontList aFontList(Application::GetDefaultDevice());
    std::vector<OUString> aNames;
    aNames.reserve(aFontList.GetFontNameCount());
    for (size_t n = 0; n < aFontList.GetFontNameCount(); ++n)
        aNames.push_back(aFontList.GetFontName(n).GetFamilyName());
    std::sort(aNames.begin(), aNames.end(),
              [](const OUString& a, const OUString& b) {
                  return o3tl::compareToIgnoreAsciiCase(a, b) < 0;
              });
    aNames.erase(std::unique(aNames.begin(), aNames.end(),
                             [](const OUString& a, const OUString& b) {
                                 return o3tl::equalsIgnoreAsciiCase(a, b);
                             }),
                 aNames.end());
    return aNames;
}

/// Text Editor > General: the four choices of what the editor types.
class EditorGeneralPage final : public OptionsPage
{
public:
    explicit EditorGeneralPage(weld::Container* pHost)
        : OptionsPage(pHost, u"optionspage_editorgeneral.ui"_ustr, u"EditorGeneralPage"_ustr,
                      u"scribe/ui/"_ustr)
        , m_xTabWidth(GetBuilder().weld_spin_button(u"tabwidth"_ustr))
        , m_xInsertSpaces(GetBuilder().weld_check_button(u"insertspaces"_ustr))
        , m_xAutoIndent(GetBuilder().weld_check_button(u"autoindent"_ustr))
        , m_xIndentAfterBrace(GetBuilder().weld_check_button(u"indentafterbrace"_ustr))
    {
        const BehaviorSettings aSettings = Settings::GetBehavior();
        m_xTabWidth->set_value(aSettings.nTabWidth);
        m_xInsertSpaces->set_active(aSettings.bInsertSpaces);
        m_xAutoIndent->set_active(aSettings.bAutoIndent);
        // indenting after a brace is a rule about the indentation auto-indent
        // lays down, so asking for it without auto-indent is asking for nothing
        m_xIndentAfterBrace->set_active(aSettings.bIndentAfterBrace);
        m_xIndentAfterBrace->set_sensitive(aSettings.bAutoIndent);
        m_xAutoIndent->connect_toggled(LINK(this, EditorGeneralPage, AutoIndentHdl));
    }

    virtual void Store() override
    {
        // Read again here rather than changed from the copy taken above: writing
        // puts the whole file back, and Scribe's Find writes the same file as it
        // goes (the history of what was searched for), so a change started from a
        // copy taken when the dialog opened would drop whatever Find added since.
        BehaviorSettings aSettings = Settings::GetBehavior();
        aSettings.nTabWidth = static_cast<sal_Int32>(m_xTabWidth->get_value());
        aSettings.bInsertSpaces = m_xInsertSpaces->get_active();
        aSettings.bAutoIndent = m_xAutoIndent->get_active();
        aSettings.bIndentAfterBrace = m_xIndentAfterBrace->get_active();
        Settings::SetBehavior(aSettings);
    }

    virtual OUString GetAllStrings() override
    {
        return GetStrings({ u"tabwidthlabel"_ustr },
                          { u"insertspaces"_ustr, u"autoindent"_ustr, u"indentafterbrace"_ustr });
    }

private:
    DECL_LINK(AutoIndentHdl, weld::Toggleable&, void);

    std::unique_ptr<weld::SpinButton> m_xTabWidth;
    std::unique_ptr<weld::CheckButton> m_xInsertSpaces;
    std::unique_ptr<weld::CheckButton> m_xAutoIndent;
    std::unique_ptr<weld::CheckButton> m_xIndentAfterBrace;
};

IMPL_LINK_NOARG(EditorGeneralPage, AutoIndentHdl, weld::Toggleable&, void)
{
    m_xIndentAfterBrace->set_sensitive(m_xAutoIndent->get_active());
}

/// Text Editor > Font and Appearance: the other settings file, the part of it that
/// is about the text itself.
class AppearancePage final : public OptionsPage
{
public:
    explicit AppearancePage(weld::Container* pHost)
        : OptionsPage(pHost, u"optionspage_appearance.ui"_ustr, u"AppearancePage"_ustr,
                      u"scribe/ui/"_ustr)
        , m_xFamilies(GetBuilder().weld_combo_box(u"families"_ustr))
        , m_xFontSize(GetBuilder().weld_spin_button(u"fontsize"_ustr))
        , m_xLineNumbers(GetBuilder().weld_check_button(u"linenumbers"_ustr))
        , m_xFoldGuides(GetBuilder().weld_combo_box(u"foldguides"_ustr))
        , m_xCurrentLine(GetBuilder().weld_combo_box(u"currentline"_ustr))
        , m_xCaretBlink(GetBuilder().weld_check_button(u"caretblink"_ustr))
        , m_xBlinkMs(GetBuilder().weld_spin_button(u"blinkms"_ustr))
    {
        for (const OUString& rName : FontFamilies())
            m_xFamilies->append(rName, rName); // the id is the name: the list holds names only

        const VisualSettings aSettings = Settings::GetVisual();
        // The name in use goes into the box's entry even when the list above does
        // not hold it -- "monospace" is a family of the font configuration rather
        // than of any one foundry -- because a box showing nothing would write a
        // different font the moment the user closed the dialog with OK without
        // touching a thing.
        m_xFamilies->set_entry_text(aSettings.aFontName);
        m_xFontSize->set_value(aSettings.nFontSize); // 0 is the system's own size
        m_xLineNumbers->set_active(aSettings.bLineNumbers);
        // in the order of VisualSettings::FoldGuideStyle
        m_xFoldGuides->append_text(u"Off"_ustr);
        m_xFoldGuides->append_text(u"Left of the block"_ustr);
        m_xFoldGuides->append_text(u"Under the block's symbols"_ustr);
        m_xFoldGuides->set_active(std::clamp<sal_Int32>(
            aSettings.nFoldGuides, VisualSettings::FoldGuidesOff,
            VisualSettings::FoldGuidesUnderSymbol));
        // in the order of VisualSettings::CurrentLineStyle
        m_xCurrentLine->append_text(u"Off"_ustr);
        m_xCurrentLine->append_text(u"Border"_ustr);
        m_xCurrentLine->append_text(u"Fill (yellow)"_ustr);
        m_xCurrentLine->set_active(std::clamp<sal_Int32>(
            aSettings.nCurrentLine, VisualSettings::CurrentLineOff,
            VisualSettings::CurrentLineFill));
        m_xCaretBlink->set_active(aSettings.bCaretBlink);
        m_xBlinkMs->set_value(aSettings.nCaretBlinkMs);
        m_xBlinkMs->set_sensitive(aSettings.bCaretBlink);
        m_xCaretBlink->connect_toggled(LINK(this, AppearancePage, CaretBlinkHdl));
    }

    virtual void Store() override
    {
        VisualSettings aSettings = Settings::GetVisual();
        // An emptied box is backing out of the choice, not asking for a font with
        // no name, so the family that is already in use stays.
        const OUString aName = m_xFamilies->get_active_text().trim();
        if (!aName.isEmpty())
            aSettings.aFontName = aName;
        aSettings.nFontSize = static_cast<sal_Int32>(m_xFontSize->get_value());
        aSettings.bLineNumbers = m_xLineNumbers->get_active();
        if (m_xFoldGuides->get_active() >= 0)
            aSettings.nFoldGuides = m_xFoldGuides->get_active();
        if (m_xCurrentLine->get_active() >= 0)
            aSettings.nCurrentLine = m_xCurrentLine->get_active();
        aSettings.bCaretBlink = m_xCaretBlink->get_active();
        aSettings.nCaretBlinkMs = static_cast<sal_Int32>(m_xBlinkMs->get_value());
        Settings::SetVisual(aSettings);
    }

    virtual OUString GetAllStrings() override
    {
        return GetStrings(
                   { u"familylabel"_ustr, u"sizelabel"_ustr, u"foldguideslabel"_ustr,
                     u"currentlinelabel"_ustr, u"blinkmslabel"_ustr },
                   { u"linenumbers"_ustr, u"caretblink"_ustr })
               + " Off Left of the block Under the block's symbols Off Border Fill (yellow)";
    }

private:
    DECL_LINK(CaretBlinkHdl, weld::Toggleable&, void);

    std::unique_ptr<weld::ComboBox> m_xFamilies;
    std::unique_ptr<weld::SpinButton> m_xFontSize;
    std::unique_ptr<weld::CheckButton> m_xLineNumbers;
    std::unique_ptr<weld::ComboBox> m_xFoldGuides;
    std::unique_ptr<weld::ComboBox> m_xCurrentLine;
    std::unique_ptr<weld::CheckButton> m_xCaretBlink;
    std::unique_ptr<weld::SpinButton> m_xBlinkMs;
};

IMPL_LINK_NOARG(AppearancePage, CaretBlinkHdl, weld::Toggleable&, void)
{
    m_xBlinkMs->set_sensitive(m_xCaretBlink->get_active());
}

/// Tabs and Windows > Tab Titles: the rest of the visual settings, which is about
/// the tab strip rather than the text, so it is a page of its own.  It writes the
/// same file the page above does, each of them reading it fresh first.
class TabsPage final : public OptionsPage
{
public:
    explicit TabsPage(weld::Container* pHost)
        : OptionsPage(pHost, u"optionspage_tabs.ui"_ustr, u"TabsPage"_ustr, u"scribe/ui/"_ustr)
        , m_xIndicator(GetBuilder().weld_combo_box(u"dirtyindicator"_ustr))
    {
        // in the order of VisualSettings::DirtyIndicator
        m_xIndicator->append_text(u"Asterisk (*)"_ustr);
        m_xIndicator->append_text(u"Dot (●)"_ustr);
        m_xIndicator->set_active(Settings::GetVisual().nDirtyIndicator);
    }

    virtual void Store() override
    {
        if (m_xIndicator->get_active() < 0)
            return; // nothing chosen: nothing to say about the mark
        VisualSettings aSettings = Settings::GetVisual();
        aSettings.nDirtyIndicator = m_xIndicator->get_active();
        Settings::SetVisual(aSettings);
    }

    virtual OUString GetAllStrings() override
    {
        return GetStrings({ u"dirtyindicatorlabel"_ustr }, {}) + " Asterisk Dot Unsaved";
    }

private:
    std::unique_ptr<weld::ComboBox> m_xIndicator;
};

template <class Page> std::unique_ptr<OptionsPage> Make(weld::Container* pHost)
{
    return std::make_unique<Page>(pHost);
}

// What Scribe has to choose between: the editor's two settings files and the tab
// strip.  A heading with no page of its own is a heading, and the dialog shows the
// first page below it when it is chosen.
const OptionsPageInfo aPages[] = {
    { "editor", "", "Text Editor", nullptr },
    { "editor.general", "editor", "General", &Make<EditorGeneralPage> },
    { "editor.appearance", "editor", "Font and Appearance", &Make<AppearancePage> },
    { "tabs", "", "Tabs and Windows", nullptr },
    { "tabs.titles", "tabs", "Tab Titles", &Make<TabsPage> },
};
}

std::span<const OptionsPageInfo> GetOptionsPages() { return aPages; }
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab: */
