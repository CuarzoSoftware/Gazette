#include <Nodes/NotificationCard.h>
#include <Core/Gazette.h>
#include <CZ/AK/AKTheme.h>
#include <CZ/Core/CZTimer.h>
#include <CZ/Core/Events/CZPointerButtonEvent.h>
#include <CZ/Core/Events/CZPointerEnterEvent.h>
#include <CZ/Core/Events/CZPointerLeaveEvent.h>
#include <linux/input-event-codes.h>

static constexpr SkScalar Padding { 12.f };
static constexpr SkScalar IconSize { 36.f };
static constexpr SkScalar ImageSize { 40.f };
static constexpr SkScalar Gap { 10.f };
static constexpr SkScalar FontSize { 13.f };
static constexpr SkScalar SmallFontSize { 11.5f };
static constexpr size_t MaxBodyLines { 4 };

static const CZAdaptiveColor ListColor { 0x80FFFFFF, 0x2EFFFFFF };
static const CZAdaptiveColor BannerShadowColor { 0x33000000, 0x66000000 };
static const CZAdaptiveColor ListShadowColor { 0x1F000000, 0x47000000 };

// Runs @p f once the current event is handled (it may destroy the card that got it)
static void Later(std::function<void()> f) noexcept
{
    CZTimer::OneShot(0, [f = std::move(f)](CZTimer*){ f(); });
}

static void SetupText(AKText &text, SkScalar size, SkFontStyle::Weight weight, CZAdaptiveColor color) noexcept
{
    text.setPassive();
    text.setFontSize(size);
    text.setFontStyle(SkFontStyle(weight, SkFontStyle::kNormal_Width, SkFontStyle::kUpright_Slant));
    text.setTextColor(color);
}

// @p text without the blank lines (and spaces) around it
static std::string Trimmed(const std::string &text) noexcept
{
    static constexpr const char *Blank { " \t\r\n" };
    const size_t first { text.find_first_not_of(Blank) };
    return first == std::string::npos ? std::string() : text.substr(first, text.find_last_not_of(Blank) - first + 1);
}

NotificationCard::NotificationCard(std::shared_ptr<Notification> notification, Style style, AKNode *parent) noexcept :
    AKRoundSolidColor(0, CZBorderRadius::Make(Radius), parent),
    m_style(style),
    m_shadow(style == Style::Banner ? 14.f : 6.f, SkIPoint::Make(0, style == Style::Banner ? 4 : 1), 0, false, this)
{
    m_shadow.setBorderRadius(CZBorderRadius::Make(Radius));
    setCursor(CZCursorShape::Default);
    layout().setWidth(Width);
    layout().setFlexShrink(0.f);
    layout().setFlexDirection(YGFlexDirectionColumn);
    layout().setPadding(YGEdgeAll, Padding);

    for (AKNode *n : std::initializer_list<AKNode*>{ &m_row, &m_texts, &m_header, &m_headerSpacer, &m_actions, &m_icon, &m_image })
        n->setPassive();

    m_row.layout().setGap(YGGutterColumn, Gap);
    m_row.layout().setAlignItems(YGAlignFlexStart);

    for (AKImageFrame *img : { &m_icon, &m_image })
    {
        img->setSizeMode(AKImageFrame::SizeMode::Contain);
        img->setAlignment(CZAlignCenter);
        img->layout().setFlexShrink(0.f);
    }

    m_icon.layout().setWidth(IconSize);
    m_icon.layout().setHeight(IconSize);
    m_image.layout().setWidth(ImageSize);
    m_image.layout().setHeight(ImageSize);

    m_texts.layout().setFlex(1.f);
    m_texts.layout().setGap(YGGutterRow, 1.f);
    m_header.layout().setAlignItems(YGAlignCenter);
    m_header.layout().setMinHeight(20.f);
    m_headerSpacer.layout().setFlex(1.f);

    SetupText(m_app, SmallFontSize, SkFontStyle::kMedium_Weight, AKTheme::SecondaryLabel);
    SetupText(m_time, SmallFontSize, SkFontStyle::kNormal_Weight, AKTheme::SecondaryLabel);
    SetupText(m_summary, FontSize, SkFontStyle::kSemiBold_Weight, AKTheme::Label);
    SetupText(m_body, FontSize, SkFontStyle::kNormal_Weight, AKTheme::Label);

    // As wide as the card lets them, the rest is cut with an ellipsis
    m_app.setTruncates(true);
    m_app.layout().setFlexShrink(1.f);
    m_time.layout().setFlexShrink(0.f);
    m_time.layout().setMargin(YGEdgeLeft, 8.f);
    m_summary.setWraps(true);
    m_summary.setMaxLines(1);
    m_body.setWraps(true);
    m_body.setMaxLines(MaxBodyLines);

    m_actions.layout().setGap(YGGutterColumn, 6.f);
    m_actions.layout().setMargin(YGEdgeTop, 10.f);

    // Close, while hovered, over the top left corner (like macOS). Only in the notification center:
    // banners are dragged away
    m_close.layout().setPositionType(YGPositionTypeAbsolute);
    m_close.setVisible(false);

    if (style == Style::Banner)
    {
        m_close.layout().setPosition(YGEdgeTop, 10.f);
        m_close.layout().setPosition(YGEdgeRight, 10.f);
    }
    else
    {
        enableChildrenClipping(false);
        m_close.layout().setPosition(YGEdgeTop, -CloseOverhang);
        m_close.layout().setPosition(YGEdgeLeft, -CloseOverhang);
    }

    m_close.onClicked = [this]{
        if (!m_notification)
            return;

        const UInt32 id { m_notification->id };
        Later([id]{ GetGazette()->close(id, Notification::CloseReason::Dismissed); });
    };

    setNotification(std::move(notification));
    updateColors();
}

void NotificationCard::setNotification(std::shared_ptr<Notification> notification) noexcept
{
    m_notification = std::move(notification);

    if (!m_notification)
        return;

    const Notification &n { *m_notification };
    m_icon.setImage(n.icon);
    m_image.setImage(n.picture);
    m_image.setVisible(n.picture != nullptr);

    m_app.setText(n.appName.empty() ? "Notification" : n.appName);
    updateTime();

    m_summary.setText(Trimmed(n.summary));
    m_summary.setVisible(!m_summary.text().empty());
    m_body.setText(Trimmed(n.body));
    m_body.setVisible(!m_body.text().empty());

    m_buttons.clear();

    // Buttons (not "default": that's clicking the notification)
    for (const auto &[key, label] : n.actions)
    {
        if (key == "default")
            continue;

        auto &button { m_buttons.emplace_back(std::make_unique<AKButton>(label, &m_actions)) };
        button->layout().setFlex(1.f);
        button->setBackgroundColor(AKTheme::ControlFill);
        button->setHoverBackgroundColor(AKTheme::ControlHoverFill);
        button->setPressedBackgroundColor(AKTheme::ControlPressedFill);
        button->onClick.subscribe(this, [this, key](const CZPointerButtonEvent &e){
            if (e.pressed || !m_notification)
                return;

            const UInt32 id { m_notification->id };
            Later([id, key]{ GetGazette()->invoke(id, key); });
        });

        if (m_buttons.size() == 3)
            break;
    }

    m_actions.setVisible(!m_buttons.empty());
}

void NotificationCard::updateTime() noexcept
{
    if (m_notification)
        m_time.setText(m_notification->timeText());
}

void NotificationCard::setHovered(bool hovered) noexcept
{
    if (m_hovered == hovered)
        return;

    m_hovered = hovered;
    m_close.setVisible(hovered && m_style == Style::List); // Banners: dragged away instead

    if (!hovered)
        m_pressed = false;

    updateColors();
}

void NotificationCard::cancelPress() noexcept
{
    if (!m_pressed)
        return;

    m_pressed = false;
    updateColors();
}

void NotificationCard::pointerButtonEvent(const CZPointerButtonEvent &e)
{
    if (e.button != BTN_LEFT || !m_notification)
        return;

    if (e.pressed)
    {
        m_pressed = true;
        updateColors();
        return;
    }

    if (!m_pressed)
        return;

    m_pressed = false;
    updateColors();

    // The default action (e.g. the app opens the chat), else it's just dismissed
    const UInt32 id { m_notification->id };

    if (m_notification->hasDefault())
        Later([id]{ GetGazette()->invoke(id, "default"); });
    else
        Later([id]{ GetGazette()->close(id, Notification::CloseReason::Dismissed); });
}

void NotificationCard::updateColors() noexcept
{
    // Not tinted while pressed
    const CZAdaptiveColor color { m_style == Style::Banner ? CZAdaptiveColor(0) : ListColor };
    setBackgroundColor(color);
    m_shadow.setColor(m_style == Style::Banner ? BannerShadowColor : ListShadowColor);
}

/* --------------------------------------- CloseButton --------------------------------------- */

// Solid (over the card's edge), with steps at least as visible as AKTheme's control fills
static const CZAdaptiveColor CloseColor { 0xFFF5F5F7, 0xFF48484C };
static const CZAdaptiveColor CloseHoverColor { 0xFFE2E2E6, 0xFF5C5C61 };
static const CZAdaptiveColor ClosePressedColor { 0xFFCDCDD2, 0xFF6E6E74 };

NotificationCard::CloseButton::CloseButton(AKNode *parent) noexcept :
    AKRoundSolidColor(0, CZBorderRadius::Make(Int32(Size / 2)), parent),
    m_shadow(4.f, SkIPoint::Make(0, 1), 0, false, this)
{
    m_shadow.setBorderRadius(CZBorderRadius::Make(Int32(Size / 2)));
    layout().setWidth(Size);
    layout().setHeight(Size);
    layout().setJustifyContent(YGJustifyCenter);
    layout().setAlignItems(YGAlignCenter);
    m_icon.setPassive();
    updateColors();
}

void NotificationCard::CloseButton::pointerEnterEvent(const CZPointerEnterEvent &e)
{
    AKRoundSolidColor::pointerEnterEvent(e);
    m_hover = true;
    updateColors();
}

void NotificationCard::CloseButton::pointerLeaveEvent(const CZPointerLeaveEvent &e)
{
    AKRoundSolidColor::pointerLeaveEvent(e);
    m_hover = m_pressed = false;
    updateColors();
}

void NotificationCard::CloseButton::pointerButtonEvent(const CZPointerButtonEvent &e)
{
    if (e.button != BTN_LEFT)
        return;

    if (e.pressed)
        m_pressed = true;
    else if (m_pressed)
    {
        m_pressed = false;

        if (onClicked)
            onClicked();
    }

    updateColors();
}

void NotificationCard::CloseButton::updateColors() noexcept
{
    setBackgroundColor(m_pressed ? ClosePressedColor : m_hover ? CloseHoverColor : CloseColor);
    m_shadow.setColor(ListShadowColor);
    m_icon.setColor(m_hover ? AKTheme::Label : AKTheme::SecondaryLabel);
}
