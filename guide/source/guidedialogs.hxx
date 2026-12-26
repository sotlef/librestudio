/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#pragma once

namespace weld
{
class Window;
}

namespace guide
{
class GuidePanel;
struct ExportOptions;

void RunCharacterDialog(weld::Window* pParent, GuidePanel& rPanel);
void RunParagraphDialog(weld::Window* pParent, GuidePanel& rPanel);
void RunFindDialog(weld::Window* pParent, GuidePanel& rPanel, bool bReplace);
void RunLinkDialog(weld::Window* pParent, GuidePanel& rPanel);
void RunImageDialog(weld::Window* pParent, GuidePanel& rPanel);
void RunSnippetsDialog(weld::Window* pParent, GuidePanel& rPanel);
void RunAnchorDialog(weld::Window* pParent, GuidePanel& rPanel);
void RunTopicPropertiesDialog(weld::Window* pParent, GuidePanel& rPanel);
void RunProjectSettingsDialog(weld::Window* pParent, GuidePanel& rPanel);
void RunQuickOpenDialog(weld::Window* pParent, GuidePanel& rPanel);
void RunNewTopicTemplateDialog(weld::Window* pParent, GuidePanel& rPanel);
void RunImportDialog(weld::Window* pParent, GuidePanel& rPanel);
bool RunExportDialog(weld::Window* pParent, GuidePanel& rPanel, ExportOptions& rOptions);
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab: */
