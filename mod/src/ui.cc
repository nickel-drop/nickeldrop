// See ui.h. Black on white only: e-ink shows grey text and lines lighter than Nickel's own.
#include "ui.h"

#include <QAbstractButton>
#include <QApplication>
#include <QEvent>
#include <QFontDatabase>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QScreen>
#include <QTimer>
#include <QTouchEvent>
#include <QTransform>
#include <QVBoxLayout>

#include <utility>

namespace ndui {

static const QColor kInk(Qt::black), kPaper(Qt::white), kPressedPrimary("#555555"), kDisabled("#888888");

// ------------------------------------------------------------------ Qt 5 and 6

void later(QObject *context, int ms, std::function<void()> action) {
    QTimer *timer = new QTimer(context);
    timer->setSingleShot(true);
    QObject::connect(timer, &QTimer::timeout, context, [timer, action] {
        timer->deleteLater();
        action();
    });
    timer->start(ms);
}

int textWidth(QFontMetrics const &metrics, QString const &text) {
#if QT_VERSION >= QT_VERSION_CHECK(5, 11, 0)
    return metrics.horizontalAdvance(text);
#else
    return metrics.width(text);
#endif
}

#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
namespace {
// As NickelModManager does: down while the finger is on the button, clicked when it lifts inside.
class TouchClick : public QObject {
public:
    explicit TouchClick(QAbstractButton *button) : QObject(button), button_(button) {
        button->setAttribute(Qt::WA_AcceptTouchEvents);
        button->installEventFilter(this);
    }

protected:
    bool eventFilter(QObject *watched, QEvent *event) override {
        if (watched != button_) return false;
        auto inside = [this, event] {
            const QList<QTouchEvent::TouchPoint> points = static_cast<QTouchEvent *>(event)->touchPoints();
            return !points.isEmpty() && button_->rect().contains(points.first().pos().toPoint());
        };
        switch (event->type()) {
        case QEvent::TouchBegin:
            if (!button_->isEnabled()) return false;
            button_->setDown(true);
            event->accept();
            return true;
        case QEvent::TouchUpdate:
            button_->setDown(inside());
            return true;
        case QEvent::TouchEnd: {
            const bool click = inside() && button_->isEnabled();
            button_->setDown(false);
            if (click) button_->click();
            return true;
        }
        case QEvent::TouchCancel:
            button_->setDown(false);
            return true;
        default:
            return false;
        }
    }

private:
    QAbstractButton *button_;
};
} // namespace
#endif

void acceptTouch(QAbstractButton *button) {
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
    new TouchClick(button);
#else
    Q_UNUSED(button);
#endif
}

// ------------------------------------------------------------------ style

static QString pick(QStringList const &families, QString const &a, QString const &b, QString const &fallback) {
    if (families.contains(a, Qt::CaseInsensitive)) return a;
    if (families.contains(b, Qt::CaseInsensitive)) return b;
    return fallback;
}

Style Style::current() {
    Style s;
    #if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    const QStringList families = QFontDatabase::families();
#else
    const QStringList families = QFontDatabase().families();
#endif
    s.sans = pick(families, "Rakuten Sans", "Avenir Next", QApplication::font().family());
    s.serif = pick(families, "Rakuten Serif", "Georgia", s.sans);
    // The Elipsa 2E has a 1404-pixel short edge at 227 ppi; the others are 300 ppi.
    const QScreen *screen = QApplication::primaryScreen();
    s.density = screen && qMin(screen->size().width(), screen->size().height()) == 1404 ? 227 : 300;
    return s;
}

int Style::px(int design) const { return qMax(1, qRound(design * density / 300.0)); }

QFont Style::font(int designPixels, bool serifFace, bool bold) const {
    QFont f(serifFace ? serif : sans);
    f.setPixelSize(px(designPixels));
    f.setBold(bold);
    f.setItalic(false);
    return f;
}

// ------------------------------------------------------------------ icons (Lucide shapes, 24-unit grid)

static QPainterPath iconPath(Icon icon) {
    QPainterPath p;
    switch (icon) {
    case Icon::Back:
        p.moveTo(12, 19); p.lineTo(5, 12); p.lineTo(12, 5);
        p.moveTo(19, 12); p.lineTo(5, 12);
        break;
    case Icon::Plus:
        p.moveTo(12, 5); p.lineTo(12, 19);
        p.moveTo(5, 12); p.lineTo(19, 12);
        break;
    case Icon::Globe:
        p.addEllipse(QPointF(12, 12), 10, 10);
        p.addEllipse(QRectF(8, 2, 8, 20));
        p.moveTo(2, 12); p.lineTo(22, 12);
        break;
    case Icon::Monitor:
        p.addRoundedRect(QRectF(2, 3, 20, 14), 2, 2);
        p.moveTo(8, 21); p.lineTo(16, 21);
        p.moveTo(12, 17); p.lineTo(12, 21);
        break;
    case Icon::Puzzle: // an app window
        p.addRoundedRect(QRectF(2, 4, 20, 16), 2, 2);
        p.moveTo(2, 9); p.lineTo(22, 9);
        p.moveTo(6, 6.5); p.lineTo(6.01, 6.5);
        p.moveTo(9, 6.5); p.lineTo(9.01, 6.5);
        break;
    case Icon::Link: {
        QPainterPath a, b;
        a.addRoundedRect(QRectF(2.5, 9, 11, 6), 3, 3);
        b.addRoundedRect(QRectF(10.5, 9, 11, 6), 3, 3);
        QTransform t;
        t.translate(12, 12); t.rotate(-45); t.translate(-12, -12);
        p.addPath(t.map(a));
        p.addPath(t.map(b));
        break;
    }
    case Icon::Book:
        p.moveTo(2, 4); p.lineTo(8, 4); p.cubicTo(10.2, 4, 12, 5.8, 12, 8); p.lineTo(12, 21);
        p.cubicTo(12, 19.3, 10.7, 18, 9, 18); p.lineTo(2, 18); p.closeSubpath();
        p.moveTo(22, 4); p.lineTo(16, 4); p.cubicTo(13.8, 4, 12, 5.8, 12, 8);
        p.moveTo(12, 21); p.cubicTo(12, 19.3, 13.3, 18, 15, 18); p.lineTo(22, 18); p.lineTo(22, 4);
        break;
    case Icon::Inbox:
        p.moveTo(22, 12); p.lineTo(16, 12); p.lineTo(14, 15); p.lineTo(10, 15); p.lineTo(8, 12); p.lineTo(2, 12);
        p.moveTo(7.2, 4); p.lineTo(16.8, 4); p.lineTo(22, 12); p.lineTo(22, 18);
        p.quadTo(22, 20, 20, 20); p.lineTo(4, 20); p.quadTo(2, 20, 2, 18); p.lineTo(2, 12); p.closeSubpath();
        break;
    case Icon::Download:
        p.moveTo(12, 3); p.lineTo(12, 15);
        p.moveTo(7, 10); p.lineTo(12, 15); p.lineTo(17, 10);
        p.moveTo(5, 21); p.lineTo(19, 21);
        break;
    case Icon::Key:
        p.addEllipse(QPointF(7.5, 15.5), 5.5, 5.5);
        p.moveTo(11.4, 11.6); p.lineTo(21, 2);
        p.moveTo(15.5, 7.5); p.lineTo(18.5, 10.5);
        break;
    case Icon::None:
        break;
    }
    return p;
}

void paintIcon(QPainter &painter, Icon icon, QRectF const &box, QColor const &ink) {
    if (icon == Icon::None) return;
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing);
    painter.translate(box.topLeft());
    painter.scale(box.width() / 24.0, box.height() / 24.0);
    QPen pen(ink, 2.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    painter.setPen(pen);
    painter.setBrush(Qt::NoBrush);
    painter.drawPath(iconPath(icon));
    painter.restore();
}

QPixmap iconPixmap(Icon icon, int side, QColor const &ink) {
    QPixmap pm(side, side);
    pm.fill(Qt::transparent);
    QPainter painter(&pm);
    paintIcon(painter, icon, QRectF(0, 0, side, side), ink);
    return pm;
}

// ------------------------------------------------------------------ buttons

Button::Button(QString const &text, Style const &style, Kind kind, QWidget *parent, int fontPx)
    : QPushButton(text, parent), style_(style), kind_(kind) {
    setFont(style.font(fontPx));
    setFocusPolicy(Qt::NoFocus);
    setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    acceptTouch(this);
}

QSize Button::sizeHint() const {
    const QFontMetrics fm(font());
    const int inset = style_.px(28);
    int w = textWidth(fm, text()) + 2 * inset;
    if (glyph_ != Icon::None) w += fm.height() + (text().isEmpty() ? 0 : style_.px(12));
    return QSize(w, fm.height() + style_.px(34));
}

void Button::paintEvent(QPaintEvent *) {
    QPainter painter(this);
    const bool down = isDown() && isEnabled();
    QColor fill = kPaper, fore = isEnabled() ? kInk : kDisabled;
    if (kind_ == Kind::Primary) {
        fill = !isEnabled() ? kDisabled : down ? kPressedPrimary : kInk;
        fore = kPaper;
    } else if (down) {
        fill = kInk;
        fore = kPaper;
    }
    painter.fillRect(rect(), fill);
    if (kind_ == Kind::Outlined) {
        const int edge = qMax(1, style_.px(2));
        painter.fillRect(QRect(0, 0, width(), edge), kInk);
        painter.fillRect(QRect(0, height() - edge, width(), edge), kInk);
        painter.fillRect(QRect(0, 0, edge, height()), kInk);
        painter.fillRect(QRect(width() - edge, 0, edge, height()), kInk);
    }
    const QFontMetrics fm(font());
    const int glyph = glyph_ == Icon::None ? 0 : fm.height();
    const int gap = glyph && !text().isEmpty() ? style_.px(12) : 0;
    const int total = glyph + gap + textWidth(fm, text());
    const int left = (width() - total) / 2;
    if (glyph) paintIcon(painter, glyph_, QRectF(left, (height() - glyph) / 2.0, glyph, glyph), fore);
    painter.setFont(font());
    painter.setPen(fore);
    painter.drawText(QRect(left + glyph + gap, 0, width() - left - glyph - gap, height()), Qt::AlignLeft | Qt::AlignVCenter, text());
}

// ------------------------------------------------------------------ header

Header::Header(Style const &style, QString const &title, QWidget *parent) : QWidget(parent), style_(style) {
    back = new Button(QString(), style, Kind::Quiet, this, 36);
    back->setGlyph(Icon::Back);
    back->setAccessibleName("Back");
    title_ = new QLabel(title, this);
    title_->setFont(style.font(40, true));
    title_->setAlignment(Qt::AlignCenter);
    title_->setTextFormat(Qt::PlainText);
    setFixedHeight(style.px(112));
}

void Header::setTitle(QString const &title) { title_->setText(title); }

void Header::resizeEvent(QResizeEvent *) {
    const int side = height();
    back->setGeometry(style_.px(8), 0, side, side - 1);
    title_->setGeometry(side + style_.px(8), 0, qMax(0, width() - 2 * (side + style_.px(8))), side - 1);
}

void Header::paintEvent(QPaintEvent *) {
    QPainter painter(this);
    painter.fillRect(rect(), kPaper);
    painter.fillRect(QRect(0, height() - 1, width(), 1), kInk);
}

// ------------------------------------------------------------------ rows

static void ruled(QFrame *frame) {
    frame->setObjectName("ndRuled");
    frame->setStyleSheet("QFrame#ndRuled { border: none; border-bottom: 1px solid black; background: white; }");
}

QLabel *text(Style const &style, QString const &value, int fontPx, QWidget *parent, bool serifFace) {
    QLabel *l = new QLabel(value, parent);
    l->setFont(style.font(fontPx, serifFace));
    l->setTextFormat(Qt::PlainText);
    l->setWordWrap(true);
    l->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    return l;
}

QFrame *sectionLabel(Style const &style, QString const &title, QWidget *parent, bool first) {
    QFrame *f = new QFrame(parent);
    ruled(f);
    QHBoxLayout *h = new QHBoxLayout(f);
    h->setContentsMargins(style.px(36), first ? style.px(20) : style.px(40), style.px(36), style.px(10));
    h->addWidget(text(style, title.toUpper(), 24, f));
    return f;
}

Row row(Style const &style, Icon icon, QString const &name, QString const &detail, QWidget *parent) {
    QFrame *f = new QFrame(parent);
    ruled(f);
    QHBoxLayout *h = new QHBoxLayout(f);
    h->setContentsMargins(style.px(36), style.px(24), style.px(36), style.px(24));
    h->setSpacing(style.px(24));
    if (icon != Icon::None) {
        QLabel *glyph = new QLabel(f);
        glyph->setPixmap(iconPixmap(icon, style.px(44), kInk));
        glyph->setFixedSize(style.px(44), style.px(44));
        h->addWidget(glyph, 0, Qt::AlignVCenter);
    }
    QVBoxLayout *col = new QVBoxLayout();
    col->setSpacing(style.px(4));
    col->addWidget(text(style, name, 32, f, true));
    if (!detail.isEmpty()) col->addWidget(text(style, detail, 26, f));
    h->addLayout(col, 1);
    QHBoxLayout *buttons = new QHBoxLayout();
    buttons->setSpacing(style.px(16));
    h->addLayout(buttons);
    return Row{f, buttons};
}

// ------------------------------------------------------------------ pages

PagedList::PagedList(Style const &style, QWidget *parent) : QWidget(parent), style_(style) {
    QVBoxLayout *outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);
    content_ = new QWidget(this);
    rows_ = new QVBoxLayout(content_);
    rows_->setContentsMargins(0, 0, 0, 0);
    rows_->setSpacing(0);
    rows_->addStretch(1);
    outer->addWidget(content_, 1);

    pager_ = new QFrame(this);
    pager_->setObjectName("ndPager");
    pager_->setStyleSheet("QFrame#ndPager { border: none; border-top: 1px solid black; background: white; }");
    QHBoxLayout *h = new QHBoxLayout(pager_);
    h->setContentsMargins(style.px(24), style.px(8), style.px(24), style.px(8));
    previous_ = new Button("Previous", style, Kind::Quiet, pager_, 28);
    next_ = new Button("Next", style, Kind::Quiet, pager_, 28);
    counter_ = text(style, QString(), 26, pager_);
    counter_->setAlignment(Qt::AlignCenter);
    h->addWidget(previous_);
    h->addWidget(counter_, 1);
    h->addWidget(next_);
    outer->addWidget(pager_);
    pager_->hide();
    QObject::connect(previous_, &QPushButton::clicked, this, [this] { setPage(page_ - 1); });
    QObject::connect(next_, &QPushButton::clicked, this, [this] { setPage(page_ + 1); });
}

void PagedList::addRow(QWidget *row) {
    rows_->insertWidget(rows_->count() - 1, row);
    items_ << row;
    if (isVisible()) later(this, 0, [this] { paginate(); });
}

void PagedList::resizeEvent(QResizeEvent *) { paginate(); }
void PagedList::showEvent(QShowEvent *) { paginate(); }

static int rowHeight(QWidget *w, int width) {
    if (w->hasHeightForWidth()) return w->heightForWidth(width);
    return w->sizeHint().height();
}

void PagedList::paginate() {
    const int width = qMax(1, this->width());
    int total = 0;
    for (const auto &w : items_) if (w) total += rowHeight(w, width);
    pageOf_.clear();
    pages_ = 1;
    if (total <= height()) {
        for (int i = 0; i < items_.size(); ++i) pageOf_ << 0;
    } else {
        const int avail = qMax(1, height() - pager_->sizeHint().height());
        int used = 0, page = 0;
        for (const auto &w : items_) {
            const int h = w ? rowHeight(w, width) : 0;
            if (used > 0 && used + h > avail) { ++page; used = 0; }
            used += h;
            pageOf_ << page;
        }
        pages_ = page + 1;
    }
    setPage(qBound(0, page_, pages_ - 1));
}

void PagedList::setPage(int page) {
    page_ = qBound(0, page, pages_ - 1);
    for (int i = 0; i < items_.size(); ++i) {
        if (items_[i]) items_[i]->setVisible(i < pageOf_.size() && pageOf_[i] == page_);
    }
    pager_->setVisible(pages_ > 1);
    counter_->setText(QString("%1 of %2").arg(page_ + 1).arg(pages_));
    previous_->setEnabled(page_ > 0);
    next_->setEnabled(page_ < pages_ - 1);
}

// ------------------------------------------------------------------ screens

Screen::Screen(Style const &s, QString const &title) : QDialog(nullptr), style(s) {
    setWindowTitle(title);
    setModal(true);
    QPalette pal = palette();
    pal.setColor(QPalette::Window, kPaper);
    pal.setColor(QPalette::WindowText, kInk);
    setPalette(pal);
    setAutoFillBackground(true);
    layout_ = new QVBoxLayout(this);
    layout_->setContentsMargins(0, 0, 0, 0);
    layout_->setSpacing(0);
    header = new Header(style, title, this);
    layout_->addWidget(header);
    if (QScreen *screen = QApplication::primaryScreen()) resize(screen->availableGeometry().size());
}

QWidget *Screen::newBody() {
    if (body_) {
        // Possibly called from a button inside it: delete it later.
        body_->hide();
        body_->deleteLater();
    }
    QWidget *b = new QWidget(this);
    layout_->addWidget(b, 1);
    body_ = b;
    return b;
}

// ------------------------------------------------------------------ notices

namespace {
class Faded : public QDialog {
public:
    Faded(QWidget *parent, QPixmap background)
        : QDialog(parent, Qt::Dialog | Qt::FramelessWindowHint), background_(std::move(background)) {}

protected:
    void paintEvent(QPaintEvent *) override {
        QPainter painter(this);
        painter.fillRect(rect(), kPaper);
        if (!background_.isNull()) {
            painter.drawPixmap(rect(), background_);
            painter.fillRect(rect(), QColor(255, 255, 255, 190));
        }
    }

private:
    QPixmap background_;
};

class Card : public QWidget {
public:
    Card(int edge, QWidget *parent) : QWidget(parent), edge_(edge) {}

protected:
    void paintEvent(QPaintEvent *) override {
        QPainter painter(this);
        painter.fillRect(rect(), kInk);
        painter.fillRect(rect().adjusted(edge_, edge_, -edge_, -edge_), kPaper);
    }

private:
    int edge_;
};
} // namespace

QDialog *notice(Style const &style, QWidget *over, QString const &title, QStringList const &lines,
                QVector<Choice> const &choices, QString const &emphasis) {
    QWidget *window = over ? over->window() : nullptr;
    QPixmap background = window ? window->grab() : QPixmap();
    Faded *d = new Faded(window, background);
    d->setAttribute(Qt::WA_DeleteOnClose);
    d->setModal(true);
    const QRect screen = QApplication::primaryScreen() ? QApplication::primaryScreen()->geometry() : QRect(0, 0, 1072, 1448);
    d->setGeometry(screen);

    QVBoxLayout *outer = new QVBoxLayout(d);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->addStretch(2);
    Card *card = new Card(qMax(2, style.px(3)), d);
    card->setFixedWidth(screen.width() * 86 / 100);
    QHBoxLayout *centre = new QHBoxLayout();
    centre->addStretch(1);
    centre->addWidget(card);
    centre->addStretch(1);
    outer->addLayout(centre);
    outer->addStretch(3);

    QVBoxLayout *col = new QVBoxLayout(card);
    col->setContentsMargins(style.px(44), style.px(40), style.px(44), style.px(40));
    col->setSpacing(style.px(16));
    col->addWidget(text(style, title, 38, card, true));
    if (!emphasis.isEmpty()) col->addWidget(text(style, emphasis, 32, card, true));
    for (const QString &line : lines) col->addWidget(text(style, line, 28, card));
    col->addSpacing(style.px(16));
    QHBoxLayout *buttons = new QHBoxLayout();
    buttons->setSpacing(style.px(24));
    for (int i = 0; i < choices.size(); ++i) {
        Button *b = new Button(choices[i].text, style, i == choices.size() - 1 && choices.size() > 1 ? Kind::Primary : Kind::Outlined, card, 30);
        b->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        buttons->addWidget(b);
        const std::function<void()> action = choices[i].action;
        QObject::connect(b, &QPushButton::clicked, d, [d, action] {
            d->close();
            if (action) action();
        });
    }
    col->addLayout(buttons);
    d->show();
    d->raise();
    d->activateWindow();
    return d;
}

// ------------------------------------------------------------------ Nickel's More menu

MenuEntry::MenuEntry(QString const &caption, Icon icon, QWidget *reference, QWidget *parent)
    : QPushButton(caption, parent), reference_(reference), icon_(icon) {
    setFocusPolicy(Qt::NoFocus);
    setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    acceptTouch(this);
    if (reference) reference->installEventFilter(this);
}

QSize MenuEntry::sizeHint() const {
    const int h = reference_ ? (reference_->height() > 1 ? reference_->height() : reference_->sizeHint().height())
                             : fontMetrics().height() * 3;
    return QSize(QPushButton::sizeHint().width(), qMax(1, h));
}

bool MenuEntry::eventFilter(QObject *watched, QEvent *event) {
    if (watched == reference_ && (event->type() == QEvent::Resize || event->type() == QEvent::Polish ||
                                  event->type() == QEvent::FontChange)) {
        updateGeometry();
        update();
    }
    return QPushButton::eventFilter(watched, event);
}

// Draws like the row below it (Help): its font, ink, text inset and icon column.
void MenuEntry::paintEvent(QPaintEvent *) {
    QPainter painter(this);
    QLabel *label = reference_ ? reference_->findChild<QLabel *>("label") : nullptr;
    QLabel *glyph = reference_ ? reference_->findChild<QLabel *>("pixmap") : nullptr;
    const QFont textFont = label ? label->font() : font();
    QColor ink = label ? label->palette().color(label->foregroundRole()) : kInk;
    const QColor paper = reference_ ? reference_->palette().color(QPalette::Window) : kPaper;
    const QColor rule = ink;
    int left = qMax(16, height() / 4);
    if (label && label->isVisible())
        left = label->mapTo(reference_, label->contentsRect().topLeft()).x() + qMax(0, label->indent());
    if (isDown()) {
        painter.fillRect(rect(), ink);
        ink = paper;
    }
    if (glyph && glyph->isVisible()) {
        const QRect column(glyph->mapTo(reference_, QPoint()), glyph->size());
        const int side = qMax(1, qRound(qMin(column.width(), column.height()) * .6));
        paintIcon(painter, icon_, QRectF(column.center().x() - side / 2.0, column.center().y() - side / 2.0, side, side), ink);
    }
    painter.setFont(textFont);
    painter.setPen(ink);
    painter.drawText(QRect(left, 0, qMax(0, width() - left), height()), Qt::AlignLeft | Qt::AlignVCenter, text());
    painter.fillRect(QRect(0, height() - 1, width(), 1), rule);
}

} // namespace ndui
