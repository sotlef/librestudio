/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#pragma once

#include <svx/weldeditview.hxx>

namespace guide
{
class GuideEditView final : public WeldEditView
{
public:
    GuideEditView();
    ~GuideEditView() override;

    void LoadRtf(const OUString& rRtf);
    OUString SaveRtf() const;
    void SetPlainText(const OUString& rText);

    void ToggleBold();
    void ToggleItalic();
    void ToggleUnderline();
    void ApplyHeading(int nLevel);

    void UndoEdit();
    void RedoEdit();
    void CutSelection();
    void CopySelection();
    void PasteSelection();
    void SelectAllText();

    OUString ToHtml() const;

protected:
    void makeEditEngine() override;
    rtl::Reference<comphelper::OAccessible> CreateAccessible() override;

private:
    SfxItemSet CurrentAttribs() const;
    void ApplyCharItem(const SfxPoolItem& rItem);
};
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab: */
