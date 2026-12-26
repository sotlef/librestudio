/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#include "guidepanel.hxx"

#include "guideeditor.hxx"

#include <osl/detail/file.h>
#include <osl/file.hxx>
#include <rtl/strbuf.hxx>
#include <rtl/ustrbuf.hxx>
#include <sal/log.hxx>
#include <vcl/svapp.hxx>
#include <vcl/weld/ScrolledWindow.hxx>
#include <vcl/weld/Widget.hxx>

#include <algorithm>
#include <set>

namespace guide
{
namespace
{
bool WriteBytesFile(const OUString& rUrl, const OString& rBytes)
{
    const sal_Int32 nSlash = rUrl.lastIndexOf('/');
    if (nSlash > 0)
        osl::Directory::createPath(rUrl.copy(0, nSlash));
    osl::File aFile(rUrl);
    if (aFile.open(osl_File_OpenFlag_Write | osl_File_OpenFlag_Create | osl_File_OpenFlag_NoExcl
                   | osl_File_OpenFlag_Trunc)
        != osl::FileBase::E_None)
        return false;
    sal_Int32 nTotal = 0;
    osl::FileBase::RC eRC = osl::FileBase::E_None;
    while (nTotal < rBytes.getLength())
    {
        sal_uInt64 nWritten = 0;
        eRC = aFile.write(rBytes.getStr() + nTotal, rBytes.getLength() - nTotal, nWritten);
        if (eRC != osl::FileBase::E_None || nWritten == 0)
            break;
        nTotal += static_cast<sal_Int32>(nWritten);
    }
    aFile.close();
    return eRC == osl::FileBase::E_None && nTotal == rBytes.getLength();
}

bool WriteUtf8File(const OUString& rUrl, const OUString& rText)
{
    return WriteBytesFile(rUrl, OUStringToOString(rText, RTL_TEXTENCODING_UTF8));
}

OUString EscapeHtmlText(const OUString& rText)
{
    OUStringBuffer aOut;
    for (sal_Int32 i = 0; i < rText.getLength(); ++i)
    {
        const sal_Unicode c = rText[i];
        switch (c)
        {
            case u'&': aOut.append("&amp;"); break;
            case u'<': aOut.append("&lt;"); break;
            case u'>': aOut.append("&gt;"); break;
            case u'"': aOut.append("&quot;"); break;
            default: aOut.append(c); break;
        }
    }
    return aOut.makeStringAndClear();
}

OUString SafeFileName(const OUString& rId)
{
    OUStringBuffer aOut;
    for (sal_Int32 i = 0; i < rId.getLength(); ++i)
    {
        const sal_Unicode c = rId[i];
        if ((c >= u'a' && c <= u'z') || (c >= u'A' && c <= u'Z') || (c >= u'0' && c <= u'9')
            || c == u'-' || c == u'_')
            aOut.append(c);
        else
            aOut.append(u'_');
    }
    if (aOut.isEmpty())
        return u"topic"_ustr;
    return aOut.makeStringAndClear();
}

OUString HtmlToPlainText(const OUString& rHtml)
{
    OUStringBuffer aOut;
    bool bInTag = false;
    bool bTagNameEnded = false;
    bool bSpace = true;
    OUString aTagName;
    auto appendChar = [&](sal_Unicode c)
    {
        if (c == u' ' || c == u'\t' || c == u'\n' || c == u'\r')
        {
            if (!bSpace)
            {
                aOut.append(u' ');
                bSpace = true;
            }
        }
        else
        {
            aOut.append(c);
            bSpace = false;
        }
    };
    for (sal_Int32 i = 0; i < rHtml.getLength(); ++i)
    {
        const sal_Unicode c = rHtml[i];
        if (bInTag)
        {
            if (c == u'>')
            {
                bInTag = false;
                OUString aName = aTagName;
                while (aName.startsWith(u"/"_ustr))
                    aName = aName.copy(1);
                if (aName == u"p" || aName == u"div" || aName == u"br" || aName == u"li"
                    || aName == u"h1" || aName == u"h2" || aName == u"h3" || aName == u"h4"
                    || aName == u"h5" || aName == u"h6" || aName == u"tr" || aName == u"pre"
                    || aName == u"blockquote" || aName == u"figure" || aName == u"figcaption"
                    || aName == u"section" || aName == u"hr" || aName == u"ul" || aName == u"ol")
                    appendChar(u' ');
            }
            else if (!bTagNameEnded
                     && ((c >= u'a' && c <= u'z') || (c >= u'A' && c <= u'Z')
                         || (c >= u'0' && c <= u'9') || (c == u'/' && aTagName.isEmpty())))
                aTagName += OUStringChar(c);
            else
                bTagNameEnded = true;
            continue;
        }
        if (c == u'<')
        {
            bInTag = true;
            bTagNameEnded = false;
            aTagName.clear();
            continue;
        }
        if (c == u'&')
        {
            const sal_Int32 nSemi = rHtml.indexOf(u';', i + 1);
            if (nSemi > i && nSemi - i <= 10)
            {
                const OUString aEntity = rHtml.copy(i + 1, nSemi - i - 1);
                sal_Unicode cDecoded = 0;
                if (aEntity == u"amp")
                    cDecoded = u'&';
                else if (aEntity == u"lt")
                    cDecoded = u'<';
                else if (aEntity == u"gt")
                    cDecoded = u'>';
                else if (aEntity == u"quot")
                    cDecoded = u'"';
                else if (aEntity == u"apos" || aEntity == u"#39")
                    cDecoded = u'\'';
                else if (aEntity == u"nbsp")
                    cDecoded = u' ';
                if (cDecoded)
                {
                    appendChar(cDecoded);
                    i = nSemi;
                    continue;
                }
            }
        }
        appendChar(c);
    }
    OUString aResult = aOut.makeStringAndClear();
    while (aResult.endsWith(u" "_ustr))
        aResult = aResult.copy(0, aResult.getLength() - 1);
    return aResult;
}

std::vector<OUString> SplitKeywords(const OUString& rKeywords)
{
    std::vector<OUString> aResult;
    sal_Int32 nStart = 0;
    for (sal_Int32 i = 0; i <= rKeywords.getLength(); ++i)
    {
        const bool bEnd = i == rKeywords.getLength();
        const sal_Unicode c = bEnd ? 0 : rKeywords[i];
        if (bEnd || c == u',' || c == u';')
        {
            OUString aPart = rKeywords.copy(nStart, i - nStart).trim();
            if (!aPart.isEmpty())
                aResult.push_back(aPart);
            nStart = i + 1;
        }
    }
    return aResult;
}

OUString EscapeJsString(const OUString& rText)
{
    OUStringBuffer aOut(u"\"");
    for (sal_Int32 i = 0; i < rText.getLength(); ++i)
    {
        const sal_Unicode c = rText[i];
        switch (c)
        {
            case u'\\': aOut.append(u"\\\\"); break;
            case u'"': aOut.append(u"\\\""); break;
            case u'\n': aOut.append(u"\\n"); break;
            case u'\r': aOut.append(u"\\r"); break;
            case u'\t': aOut.append(u"\\t"); break;
            case u'<': aOut.append(u"\\u003c"); break;
            case u'>': aOut.append(u"\\u003e"); break;
            default: aOut.append(c); break;
        }
    }
    aOut.append(u'"');
    return aOut.makeStringAndClear();
}

const char* const pSearchScript = R"JS((function() {
    var input = document.getElementById('guide-search');
    var list = document.getElementById('guide-search-results');
    if (!input || !list)
        return;
    var index = window.GUIDE_SEARCH_INDEX || [];
    function clearList() {
        while (list.firstChild)
            list.removeChild(list.firstChild);
    }
    function run() {
        var query = input.value.replace(/^\s+|\s+$/g, '').toLowerCase();
        clearList();
        if (!query)
            return;
        var terms = query.split(/\s+/);
        var count = 0;
        for (var i = 0; i < index.length && count < 50; ++i) {
            var entry = index[i];
            var haystack = (entry.t + ' ' + entry.k + ' ' + entry.x).toLowerCase();
            var matches = true;
            for (var j = 0; j < terms.length; ++j) {
                if (haystack.indexOf(terms[j]) < 0) {
                    matches = false;
                    break;
                }
            }
            if (!matches)
                continue;
            var item = document.createElement('li');
            var link = document.createElement('a');
            link.href = entry.u;
            link.textContent = entry.t;
            item.appendChild(link);
            var pos = entry.x.toLowerCase().indexOf(terms[0]);
            if (pos >= 0) {
                var start = pos > 40 ? pos - 40 : 0;
                var end = start + 120;
                var text = entry.x.substring(start, end);
                if (start > 0)
                    text = '\u2026' + text;
                if (end < entry.x.length)
                    text += '\u2026';
                var summary = document.createElement('span');
                summary.className = 'summary';
                summary.textContent = text;
                item.appendChild(summary);
            }
            list.appendChild(item);
            ++count;
        }
        if (!count) {
            var empty = document.createElement('li');
            empty.className = 'none';
            empty.textContent = 'No results';
            list.appendChild(empty);
        }
    }
    input.addEventListener('input', run);
    if (input.form)
        input.form.addEventListener('submit', function(event) {
            event.preventDefault();
            run();
        });
})();
)JS";

OUString CommonStyle()
{
    return u"nav.toc h2 a{color:inherit;text-decoration:none;}"
           ".nav-links{margin:12px 0 0;}"
           "li > ul:empty{display:none;}"
           ".search{margin:8px 0;}"
           ".search input{width:100%;box-sizing:border-box;padding:4px 6px;border:1px solid #bbb;"
           "border-radius:3px;background:#fff;color:#222;font:inherit;}"
           ".search ul{list-style:none;padding:0;margin:4px 0 0;}"
           ".search li{margin:4px 0;}"
           ".search a{text-decoration:none;}"
           ".search .summary{display:block;font-size:9pt;color:#777;}"
           ".search .none{font-size:9pt;color:#888;}"
           ".breadcrumbs{font-size:9pt;margin-bottom:12px;color:#777;}"
           ".breadcrumbs a{color:inherit;}"
           ".pager{display:flex;justify-content:space-between;gap:12px;margin-top:24px;"
           "padding-top:12px;border-top:1px solid #bbb;}"
           ".pager a{text-decoration:none;color:inherit;font-weight:bold;}"
           ".subject-index{list-style:none;padding-left:0;}"
           ".subject-index li{margin:4px 0;}"
           ".subject-index .term{font-weight:bold;}"
           "section.page{margin-bottom:32px;padding-bottom:16px;border-bottom:1px solid #ddd;}"
           "section.page:last-child{border-bottom:none;}"_ustr;
}

OUString PageFor(const OUString& rTitle, const OUString& rProjectTitle, const OUString& rToc,
                 const OUString& rBody, const GuideProjectSettings& rSettings,
                 const OUString& rHomeHref, const OUString& rTermsHref)
{
    const OUString aLang = rSettings.aLanguage.isEmpty() ? u"en"_ustr : rSettings.aLanguage;
    OUString aMeta;
    if (!rSettings.aAuthor.isEmpty())
        aMeta += u"<meta name=\"author\" content=\""_ustr + EscapeHtmlText(rSettings.aAuthor)
                 + u"\">"_ustr;
    if (!rSettings.aVersion.isEmpty())
        aMeta += u"<meta name=\"version\" content=\""_ustr + EscapeHtmlText(rSettings.aVersion)
                 + u"\">"_ustr;
    OUString aMetaText;
    if (!rSettings.aAuthor.isEmpty())
        aMetaText += rSettings.aAuthor;
    if (!rSettings.aVersion.isEmpty())
    {
        if (!aMetaText.isEmpty())
            aMetaText += u" · "_ustr;
        aMetaText += u"v"_ustr + rSettings.aVersion;
    }
    OUString aFooter;
    if (!aMetaText.isEmpty())
        aFooter = u"<p class=\"meta\">"_ustr + EscapeHtmlText(aMetaText) + u"</p>"_ustr;
    return u"<!DOCTYPE html>\n<html lang=\""_ustr + EscapeHtmlText(aLang)
           + u"\"><head><meta charset=\"utf-8\">"_ustr
           + u"<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">"_ustr
           + aMeta + u"<title>"_ustr + EscapeHtmlText(rTitle)
           + u"</title><link rel=\"stylesheet\" href=\"style.css\"></head><body>"_ustr
           + u"<nav class=\"toc\"><h2><a href=\""_ustr + EscapeHtmlText(rHomeHref) + u"\">"_ustr
           + EscapeHtmlText(rProjectTitle)
           + u"</a></h2><div class=\"search\"><input type=\"search\" id=\"guide-search\" "
             "placeholder=\"Search\" aria-label=\"Search\" autocomplete=\"off\">"
             "<ul id=\"guide-search-results\"></ul></div>"_ustr
           + rToc + u"<p class=\"nav-links\"><a href=\""_ustr + EscapeHtmlText(rTermsHref)
           + u"\">Subject Index</a></p>"_ustr + aFooter + u"</nav><main class=\"content\">"_ustr
           + rBody
           + u"</main><script src=\"search-index.js\"></script><script src=\"search.js\">"
             "</script></body></html>\n"_ustr;
}

OUString StyleForTemplate(const OUString& rTemplate)
{
    if (rTemplate == u"minimal"_ustr)
        return u"body{margin:0 auto;max-width:860px;padding:24px 32px;font-family:sans-serif;"
               "color:#111;line-height:1.55;}"
               "nav.toc{margin-bottom:24px;padding-bottom:12px;border-bottom:1px solid #ddd;}"
               "nav.toc h2{font-size:16pt;margin:0 0 8px;}"
               "nav.toc ul{list-style:none;padding-left:16px;margin:0;}"
               "nav.toc a{text-decoration:none;color:#0366d6;}"
               "nav.toc a:hover{text-decoration:underline;}"
               "main.content{padding:0;}"
               "h1,h2,h3{color:#111;line-height:1.25;margin:0.6em 0 0.3em;}"
               "h1{font-size:24pt;}"
               "h2{font-size:18pt;}"
               "h3{font-size:14pt;}"
               "p{margin:0.4em 0;}"
               "blockquote{margin:0.6em 0;padding-left:8pt;border-left:3px solid #ddd;color:#555;}"
               "pre{margin:0.6em 0;font-family:'Liberation Mono','DejaVu Sans Mono',monospace;"
               "font-size:11pt;background:#f6f8fa;padding:8pt 12pt;white-space:pre-wrap;}"
               "hr{border:none;border-top:1px solid #bbb;margin:12pt 0;}"
               "figure{margin:8pt 0;}"
               "figcaption{font-size:9pt;color:#555;margin-top:2pt;}"
               "ul,ol{margin-top:0;margin-bottom:0;padding-left:24pt;}"
               "li{margin:0;}"_ustr + CommonStyle();
    if (rTemplate == u"dark"_ustr)
        return u"body{margin:0;font-family:sans-serif;display:flex;min-height:100vh;color:#ddd;"
               "background:#121212;}"
               "nav.toc{width:240px;padding:16px;background:#1b1b1b;border-right:1px solid #333;}"
               "nav.toc h2{color:#fff;}"
               "nav.toc ul{list-style:none;padding-left:16px;}"
               "nav.toc a{text-decoration:none;color:#7cb7ff;}"
               "main.content{padding:24px 32px;max-width:860px;line-height:1.5;}"
               "h1,h2,h3{color:#fff;line-height:1.25;margin:0;font-family:sans-serif;}"
               "h1{font-size:24pt;}"
               "h2{font-size:18pt;}"
               "h3{font-size:14pt;}"
               "p{margin:0;}"
               "blockquote{margin-left:0;margin-right:0;padding-left:8pt;border-left:3px solid #444;"
               "color:#aaa;}"
               "pre{margin:0;font-family:'Liberation Mono','DejaVu Sans Mono',monospace;"
               "font-size:11pt;background:#1f1f1f;color:#ddd;padding:8pt 12pt;white-space:pre-wrap;}"
               "hr{border:none;border-top:1px solid #555;margin:12pt 0;}"
               "figure{margin:8pt 0;}"
               "figcaption{font-size:9pt;color:#aaa;margin-top:2pt;}"
               "ul,ol{margin-top:0;margin-bottom:0;padding-left:24pt;}"
               "li{margin:0;}"_ustr + CommonStyle();
    return u"body{margin:0;font-family:sans-serif;display:flex;min-height:100vh;color:#222;}"
           "nav.toc{width:240px;padding:16px;background:#f4f4f4;border-right:1px solid #ddd;}"
           "nav.toc ul{list-style:none;padding-left:16px;}"
           "nav.toc a{text-decoration:none;color:#1a4f8b;}"
           "main.content{padding:24px 32px;max-width:860px;line-height:1.5;}"
           "h1,h2,h3{color:#1a4f8b;line-height:1.25;margin:0;font-family:sans-serif;}"
           "h1{font-size:24pt;}"
           "h2{font-size:18pt;}"
           "h3{font-size:14pt;}"
           "p{margin:0;}"
           "blockquote{margin-left:0;margin-right:0;padding-left:8pt;border-left:3px solid #ddd;color:#555;}"
           "pre{margin:0;font-family:'Liberation Mono','DejaVu Sans Mono',monospace;"
           "font-size:11pt;background:#f6f8fa;padding:8pt 12pt;white-space:pre-wrap;}"
           "hr{border:none;border-top:1px solid #bbb;margin:12pt 0;}"
           "figure{margin:8pt 0;}"
           "figcaption{font-size:9pt;color:#555;margin-top:2pt;}"
           "ul,ol{margin-top:0;margin-bottom:0;padding-left:24pt;}"
           "li{margin:0;}"_ustr + CommonStyle();
}
}

GuidePanel::GuidePanel(vcl::Window* pParent)
    : InterimItemWindow(pParent, u"guide/ui/guidepanel.ui"_ustr, u"GuidePanelRoot"_ustr)
    , m_xTitle(m_xBuilder->weld_entry(u"topic_title"_ustr))
    , m_xEditorScroll(m_xBuilder->weld_scrolled_window(u"editor_scroll"_ustr, true))
{
    m_xEditor = std::make_unique<GuideEditView>();
    m_xEditWeld = std::make_unique<weld::CustomWeld>(*m_xBuilder, u"editview"_ustr, *m_xEditor);
    m_xEditor->SetModifyHdl(LINK(this, GuidePanel, EditorModifiedHdl));
    m_xEditor->SetChangeHdl([this]
                            {
                                if (!m_bSyncing)
                                    NotifyFormatChanged();
                            });
    m_xEditor->SetFindKeyHdl([this](bool bBackward)
                             {
                                 if (m_aFindState.aFindWhat.isEmpty())
                                     Say(u"Type what to find"_ustr);
                                 else if (FindNext(bBackward))
                                     Say(OUString());
                                 else
                                     Say(u"No matches found"_ustr);
                             });
    m_xEditor->SetAssetProvider([this](const OUString& rPath) -> OString
                                {
                                    const OString* pData = m_aProject.FindAsset(rPath);
                                    return pData ? *pData : OString();
                                });
    m_xEditor->SetLinkActivateHdl([this](const OUString& rTarget)
                                  { ActivateLink(rTarget); });
    m_xEditor->SetScrollChangeHdl([this] { UpdateEditorScrollBar(); });
    if (m_xEditorScroll)
        m_xEditorScroll->connect_vadjustment_value_changed(
            LINK(this, GuidePanel, EditorScrollHdl));

    if (m_xTitle)
        m_xTitle->connect_changed(LINK(this, GuidePanel, TitleChangedHdl));

    if (!m_aProject.Topics().empty())
        ShowTopic(m_aProject.Topics().front().aId);
    UpdateEditorScrollBar();
}

GuidePanel::~GuidePanel() { disposeOnce(); }

void GuidePanel::dispose()
{
    if (m_xEditor)
    {
        m_xEditor->SetChangeHdl(nullptr);
        m_xEditor->SetFindKeyHdl(nullptr);
        m_xEditor->SetScrollChangeHdl(nullptr);
    }
    m_xEditorScroll.reset();
    m_xEditWeld.reset();
    m_xEditor.reset();
    mpTopicListListener = nullptr;
    m_xTitle.reset();
    InterimItemWindow::dispose();
}

void GuidePanel::Say(const OUString& rMessage) const
{
    if (m_aMessageHdl)
        m_aMessageHdl(rMessage);
}

void GuidePanel::NotifyChanged()
{
    if (m_aChangedHdl)
        m_aChangedHdl();
}

void GuidePanel::NotifyFormatChanged()
{
    if (m_aFormatChangedHdl)
        m_aFormatChangedHdl();
}

GuideEditView& GuidePanel::Editor()
{
    return *m_xEditor;
}

OUString GuidePanel::SelectedText() const
{
    return m_xEditor ? m_xEditor->SelectedText() : OUString();
}

bool GuidePanel::FindNext(bool bBackward)
{
    if (!m_xEditor || m_aFindState.aFindWhat.isEmpty())
        return false;
    FindOptions aOptions;
    aOptions.bMatchCase = m_aFindState.bMatchCase;
    aOptions.bWholeWords = m_aFindState.bWholeWords;
    return m_xEditor->Find(m_aFindState.aFindWhat, bBackward, aOptions);
}

void GuidePanel::MarkModified()
{
    if (!m_aProject.IsModified())
    {
        m_aProject.SetModified(true);
        NotifyChanged();
    }
}

void GuidePanel::CommitCurrentTopic()
{
    if (m_sCurrentId.isEmpty() || !m_xEditor)
        return;
    if (GuideTopic* pTopic = m_aProject.Find(m_sCurrentId))
        pTopic->aContent = m_xEditor->SaveMarkdown();
}

void GuidePanel::NotifyTopicListChanged()
{
    if (mpTopicListListener)
        mpTopicListListener->TopicListChanged();
}

void GuidePanel::NotifyCurrentTopicChanged()
{
    if (mpTopicListListener)
        mpTopicListListener->CurrentTopicChanged(m_sCurrentId);
}

void GuidePanel::NotifyTopicTitleChanged(const OUString& rId, const OUString& rTitle)
{
    if (mpTopicListListener)
        mpTopicListListener->TopicTitleChanged(rId, rTitle);
}

void GuidePanel::SelectTopic(const OUString& rId)
{
    if (rId.isEmpty() || rId == m_sCurrentId || !m_aProject.Find(rId))
        return;
    CommitCurrentTopic();
    ShowTopic(rId);
}

void GuidePanel::ShowTopic(const OUString& rId)
{
    const GuideTopic* pTopic = m_aProject.Find(rId);
    if (!pTopic)
        return;
    m_bSyncing = true;
    m_sCurrentId = rId;
    if (m_xTitle)
        m_xTitle->set_text(pTopic->aTitle);
    if (m_xEditor)
    {
        m_xEditor->LoadMarkdown(pTopic->aContent);
        m_xEditor->ScrollToTop();
    }
    m_bSyncing = false;
    NotifyCurrentTopicChanged();
    NotifyFormatChanged();
    UpdateEditorScrollBar();
}

void GuidePanel::NewProject()
{
    m_aProject.Reset();
    m_sCurrentId.clear();
    NotifyTopicListChanged();
    if (!m_aProject.Topics().empty())
        ShowTopic(m_aProject.Topics().front().aId);
    else
        NotifyCurrentTopicChanged();
    NotifyChanged();
}

bool GuidePanel::OpenProject(const OUString& rUrl)
{
    GuideProject aLoaded;
    OUString aError;
    if (!aLoaded.Load(rUrl, aError))
    {
        Say(aError);
        return false;
    }
    m_aProject = std::move(aLoaded);
    m_sCurrentId.clear();
    NotifyTopicListChanged();
    if (!m_aProject.Topics().empty())
        ShowTopic(m_aProject.Topics().front().aId);
    else
        NotifyCurrentTopicChanged();
    NotifyChanged();
    return true;
}

bool GuidePanel::SaveProject(const OUString& rUrl)
{
    CommitCurrentTopic();
    OUString aError;
    if (!m_aProject.Save(rUrl, aError))
    {
        Say(aError);
        return false;
    }
    NotifyChanged();
    return true;
}

const GuideTopic* GuidePanel::CurrentTopic() const
{
    if (m_sCurrentId.isEmpty())
        return nullptr;
    return m_aProject.Find(m_sCurrentId);
}

bool GuidePanel::ApplyProjectSettings(const GuideProjectSettings& rSettings, OUString& rError)
{
    GuideProjectSettings aSettings = rSettings;
    aSettings.aTitle = aSettings.aTitle.trim();
    aSettings.aVersion = aSettings.aVersion.trim();
    aSettings.aAuthor = aSettings.aAuthor.trim();
    aSettings.aLanguage = aSettings.aLanguage.trim();
    aSettings.aCustomCss = aSettings.aCustomCss.trim();
    if (aSettings.aTemplate.isEmpty())
        aSettings.aTemplate = u"classic"_ustr;
    if (!aSettings.aStartTopic.isEmpty() && !m_aProject.Find(aSettings.aStartTopic))
        aSettings.aStartTopic.clear();
    if (!aSettings.aCustomCss.isEmpty() && !m_aProject.FindAsset(aSettings.aCustomCss))
    {
        OUString aUrl = aSettings.aCustomCss;
        if (!aUrl.startsWith(u"file:"))
        {
            OUString aConverted;
            if (aUrl.startsWith(u"/")
                && osl::FileBase::getFileURLFromSystemPath(aUrl, aConverted) == osl::FileBase::E_None)
                aUrl = aConverted;
            else
            {
                rError = u"Custom CSS file not found in the project"_ustr;
                return false;
            }
        }
        osl::File aFile(aUrl);
        OString aData;
        if (aFile.open(osl_File_OpenFlag_Read) == osl::FileBase::E_None)
        {
            OStringBuffer aBuf;
            char aChunk[16384];
            sal_uInt64 nRead = 0;
            osl::FileBase::RC eRC;
            while ((eRC = aFile.read(aChunk, sizeof aChunk, nRead)) == osl::FileBase::E_None
                   && nRead)
                aBuf.append(aChunk, static_cast<sal_Int32>(nRead));
            aFile.close();
            if (eRC == osl::FileBase::E_None)
                aData = aBuf.makeStringAndClear();
        }
        if (aData.isEmpty())
        {
            rError = u"Cannot read the custom CSS file"_ustr;
            return false;
        }
        aSettings.aCustomCss = m_aProject.AddAsset(aData, aUrl);
    }
    m_aProject.Settings() = std::move(aSettings);
    MarkModified();
    NotifyChanged();
    return true;
}

bool GuidePanel::ApplyTopicProperties(const OUString& rOldId, const TopicProperties& rProps,
                                      OUString& rError)
{
    CommitCurrentTopic();
    GuideTopic* pTopic = m_aProject.Find(rOldId);
    if (!pTopic)
    {
        rError = u"Topic not found"_ustr;
        return false;
    }
    const OUString aNewId = rProps.aId.trim();
    const OUString aTitle = rProps.aTitle.trim();
    if (aTitle.isEmpty())
    {
        rError = u"Topic title cannot be empty"_ustr;
        return false;
    }
    if (!IsValidTopicId(aNewId))
    {
        rError = u"Topic id may contain only A-Z, a-z, 0-9, '-' and '_' and cannot be empty"_ustr;
        return false;
    }
    const bool bIdChanged = aNewId != rOldId;
    if (bIdChanged)
    {
        if (m_aProject.Find(aNewId))
        {
            rError = u"A topic with this id already exists"_ustr;
            return false;
        }
        if (!m_aProject.RenameTopicId(rOldId, aNewId, rError))
            return false;
        pTopic = m_aProject.Find(aNewId);
        if (!pTopic)
            return false;
        if (m_sCurrentId == rOldId)
            m_sCurrentId = aNewId;
    }
    pTopic->aTitle = aTitle;
    pTopic->aKeywords = rProps.aKeywords.trim();
    pTopic->aDescription = rProps.aDescription.trim();
    pTopic->eStatus = rProps.eStatus;
    pTopic->bExcluded = rProps.bExcluded;
    if (m_sCurrentId == pTopic->aId)
    {
        if (m_xTitle)
        {
            m_bSyncing = true;
            m_xTitle->set_text(pTopic->aTitle);
            m_bSyncing = false;
        }
        if (bIdChanged && m_xEditor)
        {
            m_xEditor->LoadMarkdown(pTopic->aContent);
            m_xEditor->ScrollToTop();
        }
    }
    NotifyTopicListChanged();
    NotifyCurrentTopicChanged();
    MarkModified();
    NotifyChanged();
    return true;
}

bool GuidePanel::MoveTopicUp()
{
    if (m_sCurrentId.isEmpty() || !m_aProject.MoveTopicUp(m_sCurrentId))
        return false;
    NotifyTopicListChanged();
    MarkModified();
    NotifyChanged();
    return true;
}

bool GuidePanel::MoveTopicDown()
{
    if (m_sCurrentId.isEmpty() || !m_aProject.MoveTopicDown(m_sCurrentId))
        return false;
    NotifyTopicListChanged();
    MarkModified();
    NotifyChanged();
    return true;
}

bool GuidePanel::PromoteTopic()
{
    if (m_sCurrentId.isEmpty() || !m_aProject.PromoteTopic(m_sCurrentId))
        return false;
    NotifyTopicListChanged();
    MarkModified();
    NotifyChanged();
    return true;
}

bool GuidePanel::DemoteTopic()
{
    if (m_sCurrentId.isEmpty() || !m_aProject.DemoteTopic(m_sCurrentId))
        return false;
    NotifyTopicListChanged();
    MarkModified();
    NotifyChanged();
    return true;
}

bool GuidePanel::DuplicateTopic()
{
    if (m_sCurrentId.isEmpty())
        return false;
    CommitCurrentTopic();
    const OUString aNewId = m_aProject.DuplicateTopic(m_sCurrentId);
    if (aNewId.isEmpty())
        return false;
    NotifyTopicListChanged();
    ShowTopic(aNewId);
    MarkModified();
    NotifyChanged();
    return true;
}

bool GuidePanel::CanMoveTopicRelative(const OUString& rId, const OUString& rTargetId, bool bInto,
                                      bool bAfter) const
{
    return m_aProject.CanMoveTopicRelative(rId, rTargetId, bInto, bAfter);
}

bool GuidePanel::MoveTopicRelative(const OUString& rId, const OUString& rTargetId, bool bInto,
                                   bool bAfter)
{
    if (!m_aProject.MoveTopicRelative(rId, rTargetId, bInto, bAfter))
        return false;
    NotifyTopicListChanged();
    MarkModified();
    NotifyChanged();
    return true;
}

std::vector<std::pair<OUString, OUString>> GuidePanel::TopicPathChoices() const
{
    std::vector<std::pair<OUString, OUString>> aResult;
    for (const GuideTopic& rTopic : m_aProject.Topics())
    {
        std::vector<OUString> aParts;
        const GuideTopic* pCurrent = &rTopic;
        std::set<const GuideTopic*> aSeen;
        while (pCurrent && aSeen.insert(pCurrent).second)
        {
            aParts.push_back(pCurrent->aTitle);
            if (pCurrent->aParent.isEmpty())
                break;
            pCurrent = m_aProject.Find(pCurrent->aParent);
        }
        OUString aPath;
        for (auto it = aParts.rbegin(); it != aParts.rend(); ++it)
        {
            if (!aPath.isEmpty())
                aPath += u" / "_ustr;
            aPath += *it;
        }
        aResult.emplace_back(rTopic.aId, aPath);
    }
    return aResult;
}

void GuidePanel::AddTopic(bool bChild)
{
    CommitCurrentTopic();
    GuideTopic aTopic;
    aTopic.aId = m_aProject.NewId();
    aTopic.aTitle = u"Topic "_ustr + OUString::number(m_aProject.Topics().size() + 1);
    aTopic.aParent = bChild ? m_sCurrentId : OUString();
    m_aProject.Topics().push_back(std::move(aTopic));
    const OUString aId = m_aProject.Topics().back().aId;
    NotifyTopicListChanged();
    ShowTopic(aId);
    MarkModified();
    NotifyChanged();
    if (m_xTitle)
    {
        m_xTitle->grab_focus();
        m_xTitle->select_region(0, m_xTitle->get_text().getLength());
    }
    FocusEditor();
}

void GuidePanel::RequestRenameTopic()
{
    if (m_sCurrentId.isEmpty() || !m_xTitle)
        return;
    m_xTitle->grab_focus();
    m_xTitle->select_region(0, m_xTitle->get_text().getLength());
}

void GuidePanel::DeleteTopic()
{
    if (m_sCurrentId.isEmpty())
        return;
    const OUString aOld = m_sCurrentId;
    m_aProject.RemoveWithChildren(aOld);
    m_sCurrentId.clear();
    NotifyTopicListChanged();
    if (!m_aProject.Topics().empty())
        ShowTopic(m_aProject.Topics().front().aId);
    else
    {
        if (m_xTitle)
            m_xTitle->set_text(OUString());
        if (m_xEditor)
        {
            m_xEditor->LoadMarkdown(OUString());
            m_xEditor->ScrollToTop();
        }
        NotifyCurrentTopicChanged();
        NotifyFormatChanged();
        UpdateEditorScrollBar();
    }
    MarkModified();
    NotifyChanged();
}

void GuidePanel::ActivateLink(const OUString& rTarget)
{
    if (rTarget.isEmpty())
        return;
    if (rTarget.startsWith(u"#"))
    {
        if (!m_xEditor || !m_xEditor->GoToAnchor(rTarget.copy(1)))
            Say(u"Anchor not found"_ustr);
        return;
    }
    if (rTarget.startsWith(u"topic:"))
    {
        OUString aRest = rTarget.copy(6);
        const sal_Int32 nHash = aRest.indexOf(u'#');
        const OUString aId = nHash >= 0 ? aRest.copy(0, nHash) : aRest;
        const OUString aAnchor = nHash >= 0 ? aRest.copy(nHash + 1) : OUString();
        if (aId.isEmpty())
        {
            if (!m_xEditor || !m_xEditor->GoToAnchor(aAnchor))
                Say(u"Anchor not found"_ustr);
            return;
        }
        if (!m_aProject.Find(aId))
        {
            Say(u"Topic not found"_ustr);
            return;
        }
        if (aId != m_sCurrentId)
        {
            CommitCurrentTopic();
            ShowTopic(aId);
        }
        if (!aAnchor.isEmpty())
        {
            if (!m_xEditor || !m_xEditor->GoToAnchor(aAnchor))
                Say(u"Anchor not found"_ustr);
        }
        FocusEditor();
        return;
    }
    if (m_aExternalLinkHdl)
        m_aExternalLinkHdl(rTarget);
}

void GuidePanel::InsertLink(const OUString& rText, const OUString& rTarget)
{
    if (m_xEditor)
    {
        m_xEditor->InsertLink(rText, rTarget);
        MarkModified();
        NotifyFormatChanged();
    }
    FocusEditor();
}

void GuidePanel::InsertAnchor(const OUString& rName)
{
    if (m_xEditor)
    {
        m_xEditor->InsertAnchor(rName);
        MarkModified();
        NotifyFormatChanged();
    }
    FocusEditor();
}

bool GuidePanel::InsertImageFile(const OUString& rFileUrl, const OUString& rCaption,
                                 sal_Int32 nWidthPx, OUString& rError)
{
    OUString aUrl = rFileUrl;
    if (!aUrl.startsWith(u"file:"))
    {
        OUString aConverted;
        if (osl::FileBase::getFileURLFromSystemPath(aUrl, aConverted) == osl::FileBase::E_None)
            aUrl = aConverted;
    }
    OString aData;
    {
        osl::File aFile(aUrl);
        if (aFile.open(osl_File_OpenFlag_Read) != osl::FileBase::E_None)
        {
            rError = u"Cannot read the image file"_ustr;
            return false;
        }
        OStringBuffer aBuf;
        char aChunk[16384];
        sal_uInt64 nRead = 0;
        osl::FileBase::RC eRC;
        while ((eRC = aFile.read(aChunk, sizeof aChunk, nRead)) == osl::FileBase::E_None
               && nRead)
            aBuf.append(aChunk, static_cast<sal_Int32>(nRead));
        aFile.close();
        if (eRC != osl::FileBase::E_None)
        {
            rError = u"Cannot read the image file"_ustr;
            return false;
        }
        aData = aBuf.makeStringAndClear();
    }
    if (aData.isEmpty())
    {
        rError = u"The image file is empty"_ustr;
        return false;
    }
    const OUString aAssetPath = m_aProject.AddAsset(aData, aUrl);
    if (m_xEditor)
    {
        m_xEditor->InsertImage(aAssetPath, rCaption, nWidthPx);
        MarkModified();
        NotifyFormatChanged();
    }
    FocusEditor();
    return true;
}

std::vector<std::pair<OUString, OUString>> GuidePanel::TopicChoices() const
{
    std::vector<std::pair<OUString, OUString>> aResult;
    for (const GuideTopic& rTopic : m_aProject.Topics())
        aResult.emplace_back(rTopic.aId, rTopic.aTitle);
    return aResult;
}

std::vector<std::pair<OUString, OUString>> GuidePanel::SnippetChoices() const
{
    std::vector<std::pair<OUString, OUString>> aResult;
    for (const GuideSnippet& rSnippet : m_aProject.Snippets())
        aResult.emplace_back(rSnippet.aId, rSnippet.aTitle);
    return aResult;
}

void GuidePanel::SaveSnippet(const OUString& rTitle, const OUString& rContent)
{
    m_aProject.AddSnippet(rTitle, rContent);
    MarkModified();
    NotifyChanged();
}

void GuidePanel::InsertSnippet(const OUString& rId)
{
    if (!m_xEditor)
        return;
    const GuideSnippet* pSnippet = m_aProject.FindSnippet(rId);
    if (!pSnippet)
        return;
    m_xEditor->InsertPlainText(pSnippet->aContent);
    MarkModified();
    NotifyFormatChanged();
    FocusEditor();
}

void GuidePanel::DeleteSnippet(const OUString& rId)
{
    m_aProject.RemoveSnippet(rId);
    MarkModified();
    NotifyChanged();
}

void GuidePanel::ToggleBold()
{
    if (m_xEditor)
        m_xEditor->ToggleBold();
    FocusEditor();
}

void GuidePanel::ToggleItalic()
{
    if (m_xEditor)
        m_xEditor->ToggleItalic();
    FocusEditor();
}

void GuidePanel::ToggleUnderline()
{
    if (m_xEditor)
        m_xEditor->ToggleUnderline();
    FocusEditor();
}

void GuidePanel::ToggleStrikeout()
{
    if (m_xEditor)
        m_xEditor->ToggleStrikeout();
    FocusEditor();
}

void GuidePanel::ToggleSuperscript()
{
    if (m_xEditor)
        m_xEditor->ToggleSuperscript();
    FocusEditor();
}

void GuidePanel::ToggleSubscript()
{
    if (m_xEditor)
        m_xEditor->ToggleSubscript();
    FocusEditor();
}

void GuidePanel::ApplyParagraphStyle(ParagraphStyle eStyle)
{
    if (m_xEditor)
        m_xEditor->ApplyParagraphStyle(eStyle);
    FocusEditor();
}

void GuidePanel::ApplyAlignment(int nAlign)
{
    if (m_xEditor)
        m_xEditor->ApplyAlignment(nAlign);
    FocusEditor();
}

void GuidePanel::ChangeIndent(int nDelta)
{
    if (m_xEditor)
        m_xEditor->ChangeIndent(nDelta);
    FocusEditor();
}

void GuidePanel::ToggleBulletList()
{
    if (m_xEditor)
        m_xEditor->ToggleBulletList();
    FocusEditor();
}

void GuidePanel::ToggleNumberedList()
{
    if (m_xEditor)
        m_xEditor->ToggleNumberedList();
    FocusEditor();
}

void GuidePanel::InsertHorizontalRule()
{
    if (m_xEditor)
        m_xEditor->InsertHorizontalRule();
    FocusEditor();
}

void GuidePanel::UndoEdit()
{
    if (m_xEditor)
        m_xEditor->UndoEdit();
}

void GuidePanel::RedoEdit()
{
    if (m_xEditor)
        m_xEditor->RedoEdit();
}

void GuidePanel::CutSelection()
{
    if (m_xEditor)
        m_xEditor->CutSelection();
}

void GuidePanel::CopySelection()
{
    if (m_xEditor)
        m_xEditor->CopySelection();
}

void GuidePanel::PasteSelection()
{
    if (m_xEditor)
        m_xEditor->PasteSelection();
}

void GuidePanel::SelectAllText()
{
    if (m_xEditor)
        m_xEditor->SelectAllText();
}

void GuidePanel::FocusEditor()
{
    if (m_xEditor)
        m_xEditor->GrabFocus();
}

void GuidePanel::UpdateEditorScrollBar()
{
    if (m_bSyncing)
        return;
    if (!m_xEditorScroll || !m_xEditor)
        return;
    EditEngine* pEngine = m_xEditor->GetEditEngine();
    EditView* pView = m_xEditor->GetEditView();
    if (!pEngine || !pView)
        return;
    const tools::Rectangle aVis = pView->GetVisArea();
    const Size aOut = pView->GetOutputArea().GetSize();
    if (aOut.Height() <= 0)
        return;
    const int nVUpper = static_cast<int>(pEngine->GetTextHeight());
    int nVCurrentDocPos = aVis.Top();
    const int nMaxPos = std::max(0, nVUpper - static_cast<int>(aOut.Height()));
    nVCurrentDocPos = std::clamp(nVCurrentDocPos, 0, nMaxPos);
    const int nVStepIncrement = std::max(1, static_cast<int>(aOut.Height()) * 2 / 10);
    const int nVPageIncrement = std::max(1, static_cast<int>(aOut.Height()) * 8 / 10);
    int nVPageSize = static_cast<int>(aOut.Height());
    nVPageSize = std::min(nVPageSize, std::max(0, nVUpper));
    if (nVPageSize < 1)
        nVPageSize = 1;
    m_bSyncingScroll = true;
    m_xEditorScroll->vadjustment_configure(nVCurrentDocPos, std::max(nVUpper, nVPageSize),
                                           nVStepIncrement, nVPageIncrement, nVPageSize);
    if (aVis.Top() != nVCurrentDocPos)
    {
        pView->SetVisArea(tools::Rectangle(Point(0, nVCurrentDocPos), aVis.GetSize()));
        pView->Invalidate();
    }
    m_bSyncingScroll = false;
}

IMPL_LINK_NOARG(GuidePanel, EditorScrollHdl, weld::ScrolledWindow&, void)
{
    if (m_bSyncingScroll || !m_xEditor)
        return;
    EditView* pView = m_xEditor->GetEditView();
    if (!pView)
        return;
    const tools::Rectangle aVis = pView->GetVisArea();
    const int nValue = m_xEditorScroll->vadjustment_get_value();
    if (aVis.Top() == nValue)
        return;
    pView->SetVisArea(tools::Rectangle(Point(0, nValue), aVis.GetSize()));
    pView->Invalidate();
}

bool GuidePanel::ExportHtml(const OUString& rIndexUrl, const HtmlExportOptions& rOptions,
                            OUString& rError)
{
    if (m_aProject.Topics().empty())
    {
        rError = u"The project has no topics"_ustr;
        return false;
    }
    if (!m_xEditor)
    {
        rError = u"Cannot write the HTML output"_ustr;
        return false;
    }
    const bool bSingle = rOptions.aBuildMode == u"single"_ustr;
    const std::set<OUString> aSelected(rOptions.aIncluded.begin(), rOptions.aIncluded.end());
    if (aSelected.empty())
    {
        rError = u"No topics are selected for export"_ustr;
        return false;
    }
    CommitCurrentTopic();
    const sal_Int32 nSlash = rIndexUrl.lastIndexOf('/');
    const OUString aDir = nSlash > 0 ? rIndexUrl.copy(0, nSlash) : OUString();
    if (!aDir.isEmpty())
        osl::Directory::createPath(aDir);

    const GuideProjectSettings& rSettings = m_aProject.Settings();
    const OUString aProjectTitle = m_aProject.ProjectTitle();
    OString aStyle = OUStringToOString(StyleForTemplate(rSettings.aTemplate), RTL_TEXTENCODING_UTF8);
    if (!rSettings.aCustomCss.isEmpty() && !m_aProject.ReadCustomCss(aStyle))
    {
        rError = u"Cannot read the custom CSS file"_ustr;
        return false;
    }

    std::set<OUString> aKnown;
    for (const GuideTopic& rTopic : m_aProject.Topics())
        aKnown.insert(rTopic.aId);

    std::vector<const GuideTopic*> aBuildOrder;
    std::set<OUString> aVisited;
    std::function<void(const OUString&)> collect = [&](const OUString& rParent)
    {
        for (const GuideTopic& rTopic : m_aProject.Topics())
        {
            const OUString aParent = aKnown.count(rTopic.aParent) ? rTopic.aParent : OUString();
            if (aParent != rParent || !aVisited.insert(rTopic.aId).second)
                continue;
            if (aSelected.count(rTopic.aId))
                aBuildOrder.push_back(&rTopic);
            collect(rTopic.aId);
        }
    };
    collect(OUString());
    if (aBuildOrder.empty())
    {
        rError = u"No topics are selected for export"_ustr;
        return false;
    }

    std::set<OUString> aIncluded;
    for (const GuideTopic* pTopic : aBuildOrder)
        aIncluded.insert(pTopic->aId);

    auto effectiveParent = [&](const GuideTopic& rTopic) -> OUString
    {
        OUString aParent = rTopic.aParent;
        std::set<OUString> aSeen;
        while (!aParent.isEmpty() && aSeen.insert(aParent).second)
        {
            if (aIncluded.count(aParent))
                return aParent;
            const GuideTopic* pParent = m_aProject.Find(aParent);
            if (!pParent)
                break;
            aParent = pParent->aParent;
        }
        return OUString();
    };

    auto topicHref = [&](const OUString& rId) -> OUString
    {
        if (bSingle)
            return u"#topic-"_ustr + SafeFileName(rId);
        return SafeFileName(rId) + u".html"_ustr;
    };

    auto resolveLink = [&](const OUString& rUrl) -> OUString
    {
        if (!rUrl.startsWith(u"topic:"))
            return rUrl;
        const OUString aRest = rUrl.copy(6);
        const sal_Int32 nHash = aRest.indexOf(u'#');
        const OUString aId = nHash >= 0 ? aRest.copy(0, nHash) : aRest;
        const OUString aAnchor = nHash >= 0 ? aRest.copy(nHash + 1) : OUString();
        if (bSingle)
            return aAnchor.isEmpty() ? topicHref(aId) : u"#"_ustr + aAnchor;
        OUString aResult = topicHref(aId);
        if (!aAnchor.isEmpty())
            aResult += u"#"_ustr + aAnchor;
        return aResult;
    };

    std::function<void(const OUString&, OUString&)> tocLevel
        = [&](const OUString& rParent, OUString& rOut)
    {
        OUString aItems;
        for (const GuideTopic* pTopic : aBuildOrder)
        {
            if (effectiveParent(*pTopic) != rParent)
                continue;
            aItems += u"<li><a href=\""_ustr + topicHref(pTopic->aId) + u"\">"_ustr
                      + EscapeHtmlText(pTopic->aTitle) + u"</a>"_ustr;
            tocLevel(pTopic->aId, aItems);
            aItems += u"</li>"_ustr;
        }
        if (!aItems.isEmpty())
            rOut += u"<ul>"_ustr + aItems + u"</ul>"_ustr;
    };
    OUString aToc;
    tocLevel(OUString(), aToc);

    auto breadcrumbFor = [&](const GuideTopic& rTopic) -> OUString
    {
        OUString aHtml = u"<nav class=\"breadcrumbs\"><a href=\""_ustr
                         + (bSingle ? u"#top"_ustr : u"index.html"_ustr) + u"\">"_ustr
                         + EscapeHtmlText(aProjectTitle) + u"</a>"_ustr;
        std::vector<const GuideTopic*> aTrail;
        OUString aParentId = rTopic.aParent;
        std::set<OUString> aSeen;
        while (!aParentId.isEmpty() && aSeen.insert(aParentId).second)
        {
            const GuideTopic* pParent = m_aProject.Find(aParentId);
            if (!pParent)
                break;
            if (aIncluded.count(pParent->aId))
                aTrail.push_back(pParent);
            aParentId = pParent->aParent;
        }
        for (auto it = aTrail.rbegin(); it != aTrail.rend(); ++it)
            aHtml += u" / <a href=\""_ustr + topicHref((*it)->aId) + u"\">"_ustr
                     + EscapeHtmlText((*it)->aTitle) + u"</a>"_ustr;
        aHtml += u" / <span>"_ustr + EscapeHtmlText(rTopic.aTitle) + u"</span></nav>"_ustr;
        return aHtml;
    };

    auto pagerFor = [&](size_t nIndex) -> OUString
    {
        OUString aHtml = u"<nav class=\"pager\">"_ustr;
        if (nIndex > 0)
        {
            const GuideTopic* pPrev = aBuildOrder[nIndex - 1];
            aHtml += u"<a class=\"prev\" href=\""_ustr + topicHref(pPrev->aId) + u"\">&larr; "_ustr
                     + EscapeHtmlText(pPrev->aTitle) + u"</a>"_ustr;
        }
        else
            aHtml += u"<span></span>"_ustr;
        if (nIndex + 1 < aBuildOrder.size())
        {
            const GuideTopic* pNext = aBuildOrder[nIndex + 1];
            aHtml += u"<a class=\"next\" href=\""_ustr + topicHref(pNext->aId) + u"\">"_ustr
                     + EscapeHtmlText(pNext->aTitle) + u" &rarr;</a>"_ustr;
        }
        aHtml += u"</nav>"_ustr;
        return aHtml;
    };

    std::map<OUString, OUString> aBodies;
    {
        const OUString aSavedId = m_sCurrentId;
        m_bSyncing = true;
        for (const GuideTopic* pTopic : aBuildOrder)
        {
            m_xEditor->LoadMarkdown(pTopic->aContent);
            aBodies[pTopic->aId] = m_xEditor->ToHtml(resolveLink);
        }
        if (!aSavedId.isEmpty())
            if (const GuideTopic* pTopic = m_aProject.Find(aSavedId))
                m_xEditor->LoadMarkdown(pTopic->aContent);
        m_bSyncing = false;
        NotifyFormatChanged();
    }

    std::map<OUString, std::pair<OUString, std::vector<const GuideTopic*>>> aIndex;
    for (const GuideTopic* pTopic : aBuildOrder)
    {
        for (const OUString& rKeyword : SplitKeywords(pTopic->aKeywords))
        {
            auto& rEntry = aIndex[rKeyword.toAsciiLowerCase()];
            if (rEntry.first.isEmpty())
                rEntry.first = rKeyword;
            if (rEntry.second.empty() || rEntry.second.back() != pTopic)
                rEntry.second.push_back(pTopic);
        }
    }
    OUString aSubjectBody;
    if (aIndex.empty())
        aSubjectBody = u"<h1>Subject Index</h1><p>No keywords defined.</p>"_ustr;
    else
    {
        aSubjectBody = u"<h1>Subject Index</h1><ul class=\"subject-index\">"_ustr;
        for (const auto& rItem : aIndex)
        {
            const auto& rEntry = rItem.second;
            aSubjectBody += u"<li><span class=\"term\">"_ustr + EscapeHtmlText(rEntry.first)
                            + u"</span> &mdash; "_ustr;
            bool bFirst = true;
            for (const GuideTopic* pTopic : rEntry.second)
            {
                if (!bFirst)
                    aSubjectBody += u", "_ustr;
                bFirst = false;
                aSubjectBody += u"<a href=\""_ustr + topicHref(pTopic->aId) + u"\">"_ustr
                                + EscapeHtmlText(pTopic->aTitle) + u"</a>"_ustr;
            }
            aSubjectBody += u"</li>"_ustr;
        }
        aSubjectBody += u"</ul>"_ustr;
    }

    OUString aSearchIndex = u"window.GUIDE_SEARCH_INDEX = [\n"_ustr;
    for (size_t i = 0; i < aBuildOrder.size(); ++i)
    {
        const GuideTopic* pTopic = aBuildOrder[i];
        if (i > 0)
            aSearchIndex += u",\n"_ustr;
        aSearchIndex += u"{\"u\":"_ustr + EscapeJsString(topicHref(pTopic->aId))
                        + u",\"t\":"_ustr + EscapeJsString(pTopic->aTitle)
                        + u",\"k\":"_ustr + EscapeJsString(pTopic->aKeywords)
                        + u",\"x\":"_ustr + EscapeJsString(HtmlToPlainText(aBodies[pTopic->aId]))
                        + u"}"_ustr;
    }
    aSearchIndex += u"\n];\n"_ustr;

    if (!WriteBytesFile(aDir + u"/style.css"_ustr, aStyle)
        || !WriteUtf8File(aDir + u"/search-index.js"_ustr, aSearchIndex)
        || !WriteUtf8File(aDir + u"/search.js"_ustr, OUString::createFromAscii(pSearchScript)))
    {
        rError = u"Cannot write the HTML output"_ustr;
        return false;
    }
    for (const auto& [rName, rData] : m_aProject.Assets())
    {
        if (!WriteBytesFile(aDir + u"/"_ustr + rName, rData))
        {
            rError = u"Cannot write the HTML output"_ustr;
            return false;
        }
    }

    OUString aStartId = rSettings.aStartTopic;
    if (aStartId.isEmpty() || !aIncluded.count(aStartId))
        aStartId = aBuildOrder.front()->aId;

    if (bSingle)
    {
        OUString aBody = u"<h1 id=\"top\">"_ustr + EscapeHtmlText(aProjectTitle) + u"</h1>"_ustr;
        for (const GuideTopic* pTopic : aBuildOrder)
        {
            aBody += u"<section class=\"page\" id=\"topic-"_ustr + SafeFileName(pTopic->aId)
                     + u"\">"_ustr + breadcrumbFor(*pTopic) + aBodies[pTopic->aId]
                     + u"</section>"_ustr;
        }
        aBody += u"<section class=\"page\" id=\"subject-index\">"_ustr + aSubjectBody
                 + u"</section>"_ustr;
        if (!WriteUtf8File(rIndexUrl,
                           PageFor(aProjectTitle, aProjectTitle, aToc, aBody, rSettings,
                                   u"#top"_ustr, u"#subject-index"_ustr)))
        {
            rError = u"Cannot write the HTML index"_ustr;
            return false;
        }
        return true;
    }

    for (size_t i = 0; i < aBuildOrder.size(); ++i)
    {
        const GuideTopic* pTopic = aBuildOrder[i];
        const OUString aBody = breadcrumbFor(*pTopic) + aBodies[pTopic->aId] + pagerFor(i);
        const OUString aUrl = aDir + u"/"_ustr + SafeFileName(pTopic->aId) + u".html"_ustr;
        if (!WriteUtf8File(aUrl, PageFor(pTopic->aTitle, aProjectTitle, aToc, aBody, rSettings,
                                         u"index.html"_ustr, u"terms.html"_ustr)))
        {
            rError = u"Cannot write the HTML output"_ustr;
            return false;
        }
    }
    const OUString aTermsBody
        = u"<nav class=\"breadcrumbs\"><a href=\"index.html\">"_ustr
          + EscapeHtmlText(aProjectTitle) + u"</a> / <span>Subject Index</span></nav>"_ustr
          + aSubjectBody;
    if (!WriteUtf8File(aDir + u"/terms.html"_ustr,
                       PageFor(u"Subject Index"_ustr, aProjectTitle, aToc, aTermsBody, rSettings,
                               u"index.html"_ustr, u"terms.html"_ustr)))
    {
        rError = u"Cannot write the HTML output"_ustr;
        return false;
    }
    OUString aIndexBody = u"<h1>"_ustr + EscapeHtmlText(aProjectTitle) + u"</h1>"_ustr;
    if (const GuideTopic* pStart = m_aProject.Find(aStartId))
        aIndexBody += u"<p><a href=\""_ustr + topicHref(pStart->aId) + u"\">"_ustr
                      + u"Start reading: "_ustr + EscapeHtmlText(pStart->aTitle) + u"</a></p>"_ustr;
    aIndexBody += u"<p>Published by LibreStudio Guide.</p>"_ustr;
    if (!WriteUtf8File(rIndexUrl, PageFor(aProjectTitle, aProjectTitle, aToc, aIndexBody, rSettings,
                                          u"index.html"_ustr, u"terms.html"_ustr)))
    {
        rError = u"Cannot write the HTML index"_ustr;
        return false;
    }
    return true;
}

IMPL_LINK_NOARG(GuidePanel, TitleChangedHdl, weld::TextWidget&, void)
{
    if (m_bSyncing || !m_xTitle)
        return;
    GuideTopic* pTopic = m_aProject.Find(m_sCurrentId);
    if (!pTopic)
        return;
    pTopic->aTitle = m_xTitle->get_text();
    NotifyTopicTitleChanged(m_sCurrentId, pTopic->aTitle);
    MarkModified();
}

IMPL_LINK_NOARG(GuidePanel, EditorModifiedHdl, LinkParamNone*, void)
{
    if (m_bSyncing)
        return;
    MarkModified();
    NotifyFormatChanged();
    UpdateEditorScrollBar();
}


}

/* vim:set shiftwidth=4 softtabstop=4 expandtab: */
