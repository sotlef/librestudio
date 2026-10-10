/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4; fill-column: 100 -*- */
/*
 * This file is part of the LibreOffice project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#include <sal/config.h>

#include <QtAccessibleWidget.hxx>
#include <QtInstanceDrawingArea.hxx>
#include <QtInstanceDrawingArea.moc>

#include <vcl/qt/QtUtils.hxx>
#include <vcl/commandevent.hxx>
#include <vcl/event.hxx>
#include <vcl/BitmapReadAccess.hxx>
#include <vcl/bitmap.hxx>

#include <QtGui/QHelpEvent>
#include <QtGui/QMouseEvent>
#include <QtGui/QWheelEvent>
#include <QtGui/QContextMenuEvent>
#include <QtWidgets/QToolTip>

QtInstanceDrawingArea::QtInstanceDrawingArea(
    QLabel* pLabel, const rtl::Reference<comphelper::OAccessible>& rpAccessible)
    : QtInstanceWidget(pLabel)
    , m_pLabel(pLabel)
    , m_xDevice(DeviceFormat::WITHOUT_ALPHA)
    , m_pAccessible(rpAccessible)
{
    assert(m_pLabel);

    if (m_pAccessible.is())
        QtAccessibleWidget::setCustomAccessible(*m_pLabel, m_pAccessible);

    // install event filter, so eventFilter() can handle widget events
    m_pLabel->installEventFilter(this);
}

QtInstanceDrawingArea::~QtInstanceDrawingArea()
{
    if (m_pAccessible)
        m_pAccessible->dispose();
}

void QtInstanceDrawingArea::queue_draw()
{
    SolarMutexGuard g;
    GetQtInstance().RunInMainThread([&] { getQWidget()->update(); });
}

void QtInstanceDrawingArea::queue_draw_area(int x, int y, int width, int height)
{
    SolarMutexGuard g;

    GetQtInstance().RunInMainThread([&] { getQWidget()->update(x, y, width, height); });
}

void QtInstanceDrawingArea::enable_drag_source(rtl::Reference<TransferDataContainer>&, sal_uInt8)
{
    assert(false && "Not implemented yet");
}

void QtInstanceDrawingArea::set_cursor(PointerStyle ePointerStyle)
{
    SolarMutexGuard g;
    GetQtInstance().RunInMainThread([&] { getQWidget()->setCursor(toQCursor(ePointerStyle)); });
}

Point QtInstanceDrawingArea::get_pointer_position() const
{
    assert(false && "Not implemented yet");
    return Point();
}

void QtInstanceDrawingArea::set_input_context(const InputContext&)
{
    assert(false && "Not implemented yet");
}

void QtInstanceDrawingArea::im_context_set_cursor_location(const tools::Rectangle&, int)
{
    assert(false && "Not implemented yet");
}

OutputDevice& QtInstanceDrawingArea::get_ref_device() { return *m_xDevice; }

rtl::Reference<comphelper::OAccessible> QtInstanceDrawingArea::get_accessible_parent()
{
    // parent is handled via native QWidget hierarchy
    return {};
}

a11yrelationset QtInstanceDrawingArea::get_accessible_relation_set()
{
    // relations are handled natively in Qt
    return nullptr;
}

AbsoluteScreenPixelPoint QtInstanceDrawingArea::get_accessible_location_on_screen()
{
    SolarMutexGuard g;

    AbsoluteScreenPixelPoint aLocation;
    GetQtInstance().RunInMainThread([&] {
        QPoint aPos = getQWidget()->pos();
        if (QWidget* pParent = getQWidget()->parentWidget())
            aPos = pParent->mapToGlobal(aPos);
        aLocation = AbsoluteScreenPixelPoint(toPoint(aPos));
    });

    return aLocation;
}

bool QtInstanceDrawingArea::eventFilter(QObject* pObject, QEvent* pEvent)
{
    if (pObject != m_pLabel)
        return false;

    SolarMutexGuard g;
    assert(GetQtInstance().IsMainThread());

    switch (pEvent->type())
    {
        case QEvent::Paint:
            handlePaintEvent();
            return false;
        case QEvent::MouseButtonDblClick:
        case QEvent::MouseButtonPress:
        case QEvent::MouseButtonRelease:
        case QEvent::MouseMove:
        {
            const QMouseEvent* pMouseEvent = static_cast<QMouseEvent*>(pEvent);
            MouseEvent aEvent = toVclMouseEvent(*pMouseEvent);
            aEvent = MouseEvent(scaled(pMouseEvent->pos()), aEvent.GetClicks(), aEvent.GetMode(),
                                aEvent.GetButtons(), aEvent.GetModifier());
            if (pEvent->type() == QEvent::MouseMove)
                return signal_mouse_motion(aEvent);
            if (pEvent->type() == QEvent::MouseButtonRelease)
                return signal_mouse_release(aEvent);
            return signal_mouse_press(aEvent);
        }
        case QEvent::ContextMenu:
        {
            const QContextMenuEvent* pMenuEvent = static_cast<QContextMenuEvent*>(pEvent);
            CommandEvent aCEvt(scaled(pMenuEvent->pos()), CommandEventId::ContextMenu,
                               pMenuEvent->reason() == QContextMenuEvent::Mouse);
            return signal_command(aCEvt);
        }
        case QEvent::Wheel:
        {
            const QWheelEvent* pWheelEvent = static_cast<QWheelEvent*>(pEvent);
            if (!(pWheelEvent->modifiers() & Qt::ControlModifier))
                return false;
            const int nDelta = pWheelEvent->angleDelta().y();
            if (nDelta == 0)
                return false;
            CommandWheelData aWheelData(nDelta, nDelta < 0 ? -1 : 1, 3, CommandWheelMode::ZOOM,
                                        KEY_MOD1, false, false);
            CommandEvent aCEvt(scaled(pWheelEvent->position().toPoint()), CommandEventId::Wheel,
                               true, &aWheelData);
            return signal_command(aCEvt);
        }
        default:
            break;
    }

    return QtInstanceWidget::eventFilter(pObject, pEvent);
}

// The device as a QImage, without the detour through a PNG that toQPixmap()
// makes: encoding and decoding every frame is what made a large drawing area
// (the editor, at a device pixel ratio above 1) slow to appear.
static QImage toQImage(const OutputDevice& rDevice)
{
    const Bitmap aBitmap = rDevice.GetBitmap(Point(), rDevice.GetOutputSizePixel());
    BitmapScopedReadAccess pRead(aBitmap);
    if (!pRead)
        return QImage();
    const tools::Long nWidth = pRead->Width();
    const tools::Long nHeight = pRead->Height();
    QImage aImage(nWidth, nHeight, QImage::Format_RGB32);
    const ScanlineFormat eFormat = pRead->GetScanlineFormat();
    const bool bDirect = eFormat == ScanlineFormat::N32BitTcBgra
                         || eFormat == ScanlineFormat::N32BitTcBgrx;
    for (tools::Long nY = 0; nY < nHeight; ++nY)
    {
        QRgb* pTarget = reinterpret_cast<QRgb*>(aImage.scanLine(nY));
        if (bDirect)
        {
            // B, G, R, x in memory is Qt's 0xffRRGGBB on a little-endian machine
            const sal_uInt32* pSource = reinterpret_cast<const sal_uInt32*>(pRead->GetScanline(nY));
            for (tools::Long nX = 0; nX < nWidth; ++nX)
                pTarget[nX] = pSource[nX] | 0xff000000;
        }
        else
        {
            Scanline pSource = pRead->GetScanline(nY);
            for (tools::Long nX = 0; nX < nWidth; ++nX)
            {
                const BitmapColor aColor = pRead->GetColorFromData(pSource, nX);
                pTarget[nX] = qRgb(aColor.GetRed(), aColor.GetGreen(), aColor.GetBlue());
            }
        }
    }
    return aImage;
}

void QtInstanceDrawingArea::handlePaintEvent()
{
    applyDevicePixelRatio();
    tools::Rectangle aRect(Point(), m_xDevice->GetOutputSizePixel());
    aRect = m_xDevice->PixelToLogic(aRect);
    m_xDevice->Erase(aRect);
    m_aDrawHdl.Call(std::pair<vcl::RenderContext&, const tools::Rectangle&>(*m_xDevice, aRect));
    QImage aImage = toQImage(*m_xDevice);
    if (aImage.isNull())
        return;
    aImage.setDevicePixelRatio(m_fRatio);

    // set the new pixmap if it changed
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    const QPixmap aOld = m_pLabel->pixmap();
#else
    const QPixmap aOld = m_pLabel->pixmap(Qt::ReturnByValue);
#endif
    if (aOld.isNull() || aOld.toImage() != aImage)
        m_pLabel->setPixmap(QPixmap::fromImage(std::move(aImage)));
}

// The device is drawn in physical pixels (logical size times the device pixel
// ratio of the screen), so that Qt shows the pixmap 1:1 instead of scaling it
// up, which blurs the text. The DPI of the device grows with the ratio so
// that font sizes stay the same; events are brought into device pixels by
// scaled().
void QtInstanceDrawingArea::applyDevicePixelRatio()
{
    const qreal fRatio = m_pLabel->devicePixelRatioF();
    if (fRatio == m_fRatio && m_bRatioApplied)
        return;
    if (!m_bRatioApplied)
    {
        m_nBaseDPIX = m_xDevice->GetDPIX();
        m_nBaseDPIY = m_xDevice->GetDPIY();
    }
    m_bRatioApplied = true;
    m_fRatio = fRatio;
    m_xDevice->SetDPIX(m_nBaseDPIX * fRatio + 0.5);
    m_xDevice->SetDPIY(m_nBaseDPIY * fRatio + 0.5);
}

Point QtInstanceDrawingArea::scaled(const QPoint& rPos) const
{
    return Point(qRound(rPos.x() * m_fRatio), qRound(rPos.y() * m_fRatio));
}

void QtInstanceDrawingArea::handleResizeEvent()
{
    applyDevicePixelRatio();
    const QMargins aMargins = m_pLabel->contentsMargins();
    const QSize aMarginSize(aMargins.left() + aMargins.right(), aMargins.top() + aMargins.bottom());
    const QSize aLabelSize = m_pLabel->size() - aMarginSize;
    const Size aOutputSize(qRound(aLabelSize.width() * m_fRatio),
                           qRound(aLabelSize.height() * m_fRatio));
    m_xDevice->SetOutputSizePixel(aOutputSize);

    signal_size_allocate(Size(qRound(m_pLabel->width() * m_fRatio),
                              qRound(m_pLabel->height() * m_fRatio)));
}

bool QtInstanceDrawingArea::handleToolTipEvent(const QHelpEvent& rHelpEvent)
{
    tools::Rectangle aHelpArea(scaled(rHelpEvent.pos()), Size(0, 0));
    const OUString sToolTipText = signal_query_tooltip(aHelpArea);
    if (sToolTipText.isEmpty())
        return QtInstanceWidget::handleToolTipEvent(rHelpEvent);

    const QPoint aPos = getQWidget()->mapToGlobal(
        QPoint(qRound(aHelpArea.Left() / m_fRatio), qRound(aHelpArea.Top() / m_fRatio)));
    QToolTip::showText(aPos, toRichTextTooltip(sToolTipText), getQWidget());
    return true;
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab cinoptions=b1,g0,N-s cinkeys+=0=break: */
