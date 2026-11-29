// NickelDrop's screens: full-screen pages and notices drawn to match Nickel's own settings pages.
//
// The look (serif titles and rows, small uppercase section labels, black rules, buttons that
// invert while pressed, pages instead of scrolling, notices over a faded copy of the screen) and
// parts of the approach follow NickelModManager by Nico Verbruggen (MIT licence,
// https://github.com/nicoverbruggen/NickelModManager). Icons are drawn from Lucide's shapes
// (ISC licence, https://lucide.dev).
#pragma once

#include <QDialog>
#include <QFont>
#include <QFrame>
#include <QIcon>
#include <QLabel>
#include <QPointer>
#include <QPushButton>
#include <QString>
#include <QVector>

#include <functional>

class QAbstractButton;
class QFontMetrics;
class QVBoxLayout;
class QHBoxLayout;

namespace ndui {

// For both Qt 6 (firmware 5.18 and 6.x) and Qt 5.2.1 (firmware 4.x), which lacks functor timers,
// QFontMetrics::horizontalAdvance and turning taps into clicks for widgets that aren't Nickel's.

// Runs `action` once after `ms`, on `context`'s thread; deleting `context` cancels it.
void later(QObject *context, int ms, std::function<void()> action);
// On Qt 5 (firmware 4.x, which delivers taps as touch events): the button takes the touch itself
// and clicks when the finger lifts inside it. Does nothing on Qt 6.
void acceptTouch(QAbstractButton *button);
int textWidth(QFontMetrics const &metrics, QString const &text);

enum class Icon { None, Back, Plus, Globe, Monitor, Puzzle, Link, Book, Inbox, Download, Key };

// Sizes are given for a 300 ppi screen and scaled (the Elipsa 2E is 227 ppi).
struct Style {
    int density = 300;
    QString sans, serif;
    static Style current();
    int px(int design) const;
    QFont font(int designPixels, bool serifFace = false, bool bold = false) const;
};

// A glyph drawn with lines, in a square of `side` pixels.
QPixmap iconPixmap(Icon icon, int side, QColor const &ink);
void paintIcon(QPainter &painter, Icon icon, QRectF const &box, QColor const &ink);

enum class Kind { Outlined, Primary, Quiet };

class Button : public QPushButton {
public:
    Button(QString const &text, Style const &style, Kind kind, QWidget *parent, int fontPx = 28);
    void setGlyph(Icon icon) { glyph_ = icon; update(); }
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override { return sizeHint(); }

protected:
    void paintEvent(QPaintEvent *) override;

private:
    Style style_;
    Kind kind_;
    Icon glyph_ = Icon::None;
};

// Back arrow, title in the middle, a rule below.
class Header : public QWidget {
public:
    Header(Style const &style, QString const &title, QWidget *parent);
    Button *back;
    void setTitle(QString const &title);

protected:
    void resizeEvent(QResizeEvent *) override;
    void paintEvent(QPaintEvent *) override;

private:
    Style style_;
    QLabel *title_;
};

// Rows on pages, with Previous and Next, instead of a scroll area (scrolling flickers on e-ink).
class PagedList : public QWidget {
public:
    PagedList(Style const &style, QWidget *parent);
    void addRow(QWidget *row);
    void setPage(int page);
    int page() const { return page_; }

protected:
    void resizeEvent(QResizeEvent *) override;
    void showEvent(QShowEvent *) override;

private:
    void paginate();
    Style style_;
    QWidget *content_;
    QVBoxLayout *rows_;
    QWidget *pager_;
    Button *previous_, *next_;
    QLabel *counter_;
    QVector<QPointer<QWidget>> items_;
    QVector<int> pageOf_;
    int pages_ = 1;
    int page_ = 0;
};

// The parts of a page that callers fill.
QFrame *sectionLabel(Style const &style, QString const &title, QWidget *parent, bool first = false);

struct Row {
    QFrame *frame;
    QHBoxLayout *buttons; // add buttons here
};
Row row(Style const &style, Icon icon, QString const &name, QString const &detail, QWidget *parent);

QLabel *text(Style const &style, QString const &value, int fontPx, QWidget *parent, bool serifFace = false);

// A full-screen page: header, then a body that can be replaced while the page stays up.
class Screen : public QDialog {
public:
    Screen(Style const &style, QString const &title);
    Header *header;
    // Replaces what's below the header. The old body is deleted.
    QWidget *newBody();
    Style style;

private:
    QVBoxLayout *layout_;
    QPointer<QWidget> body_;
};

// A notice: a bordered card over a faded copy of the screen, with buttons. The first button is
// the quiet choice, the last the main one. Each button closes the notice, then calls its action.
struct Choice {
    QString text;
    std::function<void()> action;
};
QDialog *notice(Style const &style, QWidget *over, QString const &title, QStringList const &lines,
                QVector<Choice> const &choices, QString const &emphasis = QString());

// A row for Nickel's More menu that copies the look of the row it's placed above.
class MenuEntry : public QPushButton {
public:
    MenuEntry(QString const &caption, Icon icon, QWidget *reference, QWidget *parent);
    QSize sizeHint() const override;

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;
    void paintEvent(QPaintEvent *) override;

private:
    QPointer<QWidget> reference_;
    Icon icon_;
};

} // namespace ndui
