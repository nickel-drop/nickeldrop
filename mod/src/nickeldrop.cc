// NickelDrop mod for Nickel (the Kobo's own reading app).
//
// A thin bridge between Nickel and nickeldrop (../nickeldrop), which does all the network work:
//
//   - While Wi-Fi is on, it runs "nickeldrop poll" now and then: when Wi-Fi comes on, every
//     4 minutes, every 20 seconds while a book is downloading, and every 5 seconds while a
//     connect code is out. nickeldrop answers with JSON and starts downloads in the background
//     itself, so nothing here waits on the network.
//   - Books that arrived: Nickel looks for new books (as NickelMenu's rescan_books does) and
//     shows a toast.
//   - Links: a notice, "Open" or "Later".
//   - A browser or app asking to connect (after someone typed this Kobo's code): "Allow" or
//     "Refuse".
//   - The NickelDrop screen, full screen like Nickel's settings pages (ui.cc), from "NickelDrop"
//     in Nickel's More menu: connected browsers and apps, with Remove; links and books waiting;
//     and "Connect a browser or app", which shows a code on a page of its own.
//
// It runs inside Nickel, so it does as little as it can: no threads, no waiting, no files on
// the Kobo's storage kept open, and every Nickel function it uses is optional. If one is
// missing on some firmware, that part is skipped.
//
// Files (all in .adds/nickeldrop on the Kobo's storage):
//   nickeldrop      the program it runs
//   setup.json / device.json  from the web installer; without them the mod does nothing
//   mod-off         if this file exists, the mod does nothing (no restart needed)
//   mod-installed   written at each start: "<mod version> <firmware>", for the installer
// Deleting the .adds/nickeldrop folder removes the mod at the next start.

#include <QApplication>
#include <QByteArray>
#include <QDateTime>
#include <QDialog>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFont>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QBoxLayout>
#include <QEvent>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLocale>
#include <QMetaObject>
#include <QPointer>
#include <QProcess>
#include <QPushButton>
#include <QScreen>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>
#include <QWidget>

#include <functional>
#include <initializer_list>
#include <memory>
#include <utility>

#include <dlfcn.h>
#include <link.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>

#include <NickelHook.h>

#include "ui.h"

#ifndef NICKELDROP_VERSION
#define NICKELDROP_VERSION "0.4.1"
#endif

#define ND_DIR "/mnt/onboard/.adds/nickeldrop"

static const int kFirstPollMs = 45 * 1000;      // let Nickel finish starting up first
static const int kTickMs = 3 * 1000;            // how often files and Wi-Fi are checked (stat and /sys only)
static const qint64 kIdlePollMs = 4 * 60 * 1000;
static const qint64 kBusyPollMs = 20 * 1000;    // while a book is downloading
static const qint64 kFastPollMs = 5 * 1000;     // while a connect code is out
static const int kPollTimeoutMs = 40 * 1000;
static const int kCommandTimeoutMs = 30 * 1000;

// ------------------------------------------------------------------ Nickel functions (all optional)

typedef void PlugWorkflowManager;
typedef void MainWindowController;
typedef void BrowserWorkflowManager;

static PlugWorkflowManager *(*PlugWorkflowManager_sharedInstance)();
static void (*PlugWorkflowManager_sync)(PlugWorkflowManager *);
static MainWindowController *(*MainWindowController_sharedInstance)();
static void (*MainWindowController_toast)(MainWindowController *, QString const &, QString const &, int);
static BrowserWorkflowManager *(*BrowserWorkflowManager_sharedInstance)();
static void (*BrowserWorkflowManager_ctor)(BrowserWorkflowManager *, QObject *);
static void (*BrowserWorkflowManager_openBrowser)(BrowserWorkflowManager *, bool, QUrl *, QString *);
static void (*BrowserWorkflowManager_openBrowserQt6)(BrowserWorkflowManager *, bool, QUrl *, QString *, bool);

// Same symbols as the Qt6 NickelMenu fork uses for rescan_books, toasts and nickel_browser.
static struct nh_dlsym NickelDropDlsym[] = {
    {.name = "_ZN19PlugWorkflowManager14sharedInstanceEv", .out = nh_symoutptr(PlugWorkflowManager_sharedInstance), .desc = "rescan", .optional = true},
    {.name = "_ZN19PlugWorkflowManager4syncEv", .out = nh_symoutptr(PlugWorkflowManager_sync), .desc = "rescan", .optional = true},
    {.name = "_ZN20MainWindowController14sharedInstanceEv", .out = nh_symoutptr(MainWindowController_sharedInstance), .desc = "toast", .optional = true},
    {.name = "_ZN20MainWindowController5toastERK7QStringS2_i", .out = nh_symoutptr(MainWindowController_toast), .desc = "toast", .optional = true},
    {.name = "_ZN22BrowserWorkflowManager14sharedInstanceEv", .out = nh_symoutptr(BrowserWorkflowManager_sharedInstance), .desc = "browser", .optional = true},
    {.name = "_ZN22BrowserWorkflowManagerC1EP7QObject", .out = nh_symoutptr(BrowserWorkflowManager_ctor), .desc = "browser (4.11.11911+)", .optional = true},
    {.name = "_ZN22BrowserWorkflowManager11openBrowserEbRK4QUrlRK7QString", .out = nh_symoutptr(BrowserWorkflowManager_openBrowser), .desc = "browser (Qt5)", .optional = true},
    {.name = "_ZN22BrowserWorkflowManager11openBrowserEbRK4QUrlRK7QStringb", .out = nh_symoutptr(BrowserWorkflowManager_openBrowserQt6), .desc = "browser (Qt6)", .optional = true},
    {0},
};

static int nickeldrop_init();

static struct nh_info NickelDropInfo = {
    .name = "NickelDrop",
    .desc = "Collects books and links sent to this Kobo in the background, and connects browsers and apps.",
    .uninstall_flag = ND_DIR "/uninstall-mod",
    .uninstall_xflag = ND_DIR,
    .failsafe_delay = 10,
};

NickelHook(
    .init = &nickeldrop_init,
    .info = &NickelDropInfo,
    .hook = nullptr,
    .dlsym = NickelDropDlsym,
)

// A symbol that resolves to something outside executable code is treated as missing.
static bool in_executable_memory(const void *address) {
    struct Range { uintptr_t address; bool found; };
    Range range = {reinterpret_cast<uintptr_t>(address) & ~uintptr_t(1), false}; // Thumb bit
    if (!range.address) return false;
    dl_iterate_phdr([](struct dl_phdr_info *info, size_t, void *opaque) -> int {
        Range &r = *static_cast<Range *>(opaque);
        for (unsigned i = 0; i < info->dlpi_phnum; ++i) {
            const auto &p = info->dlpi_phdr[i];
            if (p.p_type != PT_LOAD || !(p.p_flags & PF_X) || !(p.p_flags & PF_R)) continue;
            const uintptr_t start = info->dlpi_addr + p.p_vaddr;
            if (r.address >= start && r.address - start + 2 <= p.p_memsz) { r.found = true; return 1; }
        }
        return 0;
    }, &range);
    return range.found;
}

static void toast(QString const &primary, QString const &secondary, int ms = 4000) {
    if (!MainWindowController_sharedInstance || !MainWindowController_toast) {
        nh_log("toast unavailable: %s / %s", qPrintable(primary), qPrintable(secondary));
        return;
    }
    MainWindowController *mwc = MainWindowController_sharedInstance();
    if (mwc) MainWindowController_toast(mwc, primary, secondary, ms);
}

static bool rescan_books() {
    if (!PlugWorkflowManager_sharedInstance || !PlugWorkflowManager_sync) return false;
    PlugWorkflowManager *wf = PlugWorkflowManager_sharedInstance();
    if (!wf) return false;
    PlugWorkflowManager_sync(wf);
    return true;
}

static bool open_browser(QString const &address) {
    if (!BrowserWorkflowManager_openBrowser && !BrowserWorkflowManager_openBrowserQt6) return false;
    static BrowserWorkflowManager *bwm = nullptr; // made once, kept for Nickel's lifetime
    if (!bwm) {
        if (BrowserWorkflowManager_sharedInstance) {
            bwm = BrowserWorkflowManager_sharedInstance();
        } else if (BrowserWorkflowManager_ctor) {
            // Nickel's object size isn't known: allocate generously, as NickelHook advises.
            void *storage = ::operator new(2048);
            memset(storage, 0, 2048);
            BrowserWorkflowManager_ctor(storage, nullptr);
            bwm = storage;
        }
        if (!bwm) return false;
    }
    // Nickel may use these after this returns, so they live on the heap (as in NickelMenu).
    QUrl *url = new QUrl(address);
    QString *css = new QString();
    if (BrowserWorkflowManager_openBrowser)
        BrowserWorkflowManager_openBrowser(bwm, true, url, css);
    else
        BrowserWorkflowManager_openBrowserQt6(bwm, true, url, css, false);
    return true;
}

// ------------------------------------------------------------------ text

using ndui::Icon;

static QJsonObject error_result(QString const &text) {
    QJsonObject o;
    o.insert("ok", false);
    o.insert("error", text);
    return o;
}

static QString kind_text(QString const &kind) {
    if (kind == "browser") return "Web browser";
    if (kind == "desktop") return "Desktop app";
    if (kind == "extension") return "Browser extension";
    if (kind == "pc") return "PC";
    return "App";
}

static Icon kind_icon(QString const &kind) {
    if (kind == "browser" || kind == "extension") return Icon::Globe;
    if (kind == "desktop" || kind == "pc") return Icon::Monitor;
    return Icon::Puzzle;
}

static QString date_text(double ms) {
    return ms > 0 ? QLocale::c().toString(QDateTime::fromMSecsSinceEpoch(qint64(ms)).date(), "d MMM yyyy") : QString();
}

static QString short_text(QString const &s, int n) {
    return s.length() > n ? s.left(n - 3) + "..." : s;
}

// "example.com/articles/the-long-read" for showing an address.
static QString address_text(QString const &url) {
    const QUrl u(url);
    QString s = u.host();
    if (s.startsWith("www.")) s = s.mid(4);
    QString path = u.path();
    if (path.length() > 1) s += path;
    return short_text(s.isEmpty() ? url : s, 70);
}

// ------------------------------------------------------------------ Nickel's More menu

// Puts "NickelDrop" in Nickel's More menu, above Help, as NickelModManager does for Manage Mods:
// by watching widgets as Nickel builds them (matched by object name, not translated labels).
// Nothing in Nickel is patched; if the names change on some firmware, the entry just doesn't appear.
class MoreMenu : public QObject {
public:
    MoreMenu(QObject *owner, std::function<bool()> wanted, std::function<void()> open)
        : QObject(owner), wanted_(std::move(wanted)), open_(std::move(open)) {
        qApp->installEventFilter(this);
    }

private:
    std::function<bool()> wanted_;
    std::function<void()> open_;
    bool queued_ = false;

    void insert(QWidget *help) {
        if (help->objectName() != "helpButton") return;
        QWidget *parent = help->parentWidget();
        QBoxLayout *layout = parent ? qobject_cast<QBoxLayout *>(parent->layout()) : nullptr;
        if (!layout || layout->indexOf(help) < 0 || parent->findChild<QPushButton *>("nickelDropButton")) return;
        if (!wanted_()) return;
        auto *button = new ndui::MenuEntry("NickelDrop", Icon::Inbox, help, parent);
        button->setObjectName("nickelDropButton");
        layout->insertWidget(layout->indexOf(help), button);
        button->show();
        QObject::connect(button, &QPushButton::clicked, this, [this] { open_(); });
        nh_log("added NickelDrop to the More menu");
    }

    void scan() {
        queued_ = false;
        for (QWidget *w : QApplication::allWidgets())
            if (w->objectName() == "helpButton") insert(w);
    }

    bool eventFilter(QObject *watched, QEvent *event) override {
        const QEvent::Type type = event->type();
        if ((type == QEvent::Polish || type == QEvent::Show) && watched->isWidgetType() &&
            watched->objectName() == "helpButton") {
            insert(static_cast<QWidget *>(watched)); // before More is first drawn
        } else if (type == QEvent::Show && watched->isWidgetType() && !queued_) {
            queued_ = true;
            ndui::later(this, 0, [this] { scan(); });
        }
        return QObject::eventFilter(watched, event);
    }
};

// ------------------------------------------------------------------ the mod

struct Link {
    QString id, title, url, from; // opened through "nickeldrop open-link <id>"
    QString left;                 // how long it waits on the relay ("5 h left"), if it says
};

struct Request {
    QString id, name, kind, country;
};

class NickelDrop : public QObject {
public:
    explicit NickelDrop(QObject *parent) : QObject(parent) {
        timer.setInterval(kTickMs);
        QObject::connect(&timer, &QTimer::timeout, this, [this] { tick(); });
        ndui::later(this, kFirstPollMs, [this] { timer.start(); tick(); });
        codeTimer.setInterval(15 * 1000);
        QObject::connect(&codeTimer, &QTimer::timeout, this, [this] { codeTick(); });
        new MoreMenu(this, [] { return ownsAccount(); }, [this] { openScreen(); });
    }

private:
    QTimer timer, codeTimer;
    QPointer<QProcess> pollProc;
    QPointer<QDialog> popup;        // a link or a connect request
    QPointer<ndui::Screen> screen;  // the NickelDrop screen
    QPointer<QLabel> minutesLabel;  // on the code page
    QList<Link> links;
    QList<Request> requests;
    QSet<QString> asked; // connect requests already shown
    bool wifiWasUp = false;
    bool busy = false; // a book is downloading or waiting
    bool fast = false; // a connect code is out
    bool loading = false;
    bool onCodePage = false;
    qint64 lastPoll = 0;
    QString code;
    qint64 codeExpires = 0;
    QJsonObject last; // what "nickeldrop manage" said last

    static qint64 now() { return QDateTime::currentMSecsSinceEpoch(); }

    static ndui::Style const &style() {
        static const ndui::Style s = ndui::Style::current();
        return s;
    }

    // Wi-Fi is up when a network interface other than loopback says so. Cheap: /sys only.
    static bool wifiUp() {
        const QStringList names = QDir("/sys/class/net").entryList(QDir::Dirs | QDir::NoDotAndDotDot);
        for (const QString &name : names) {
            if (name == "lo") continue;
            QFile f("/sys/class/net/" + name + "/operstate");
            if (f.open(QIODevice::ReadOnly) && f.readAll().trimmed() == "up") return true;
        }
        return false;
    }

    static bool setUp() {
        return ownsAccount();
    }

    static bool ownsAccount() { // set up from the web installer
        return QFileInfo::exists(ND_DIR "/device.json") || QFileInfo::exists(ND_DIR "/setup.json");
    }

    bool codeValid() const { return !code.isEmpty() && codeExpires > now(); }

    // What notices go over: the NickelDrop screen when it's up, else the reading app's window.
    QWidget *host() const {
        if (screen && screen->isVisible()) return screen;
        QWidget *w = QApplication::activeWindow();
        while (w && w == popup.data()) w = w->parentWidget();
        return w;
    }

    // Runs "nickeldrop <args>", which prints one JSON object; `done` gets it (or an error).
    void run(QStringList const &args, std::function<void(QJsonObject const &)> done,
             int timeoutMs = kCommandTimeoutMs, QPointer<QProcess> *slot = nullptr) {
        const QString exe = ND_DIR "/nickeldrop";
        if (!QFileInfo(exe).isExecutable()) {
            done(error_result("nickeldrop is missing from .adds/nickeldrop."));
            return;
        }
        QProcess *p = new QProcess(this);
        if (slot) *slot = p;
        p->setProgram(exe);
        p->setArguments(args);
        p->setProcessChannelMode(QProcess::SeparateChannels);
        p->setStandardInputFile(QProcess::nullDevice());
        auto called = std::make_shared<bool>(false);
        auto finish = [p, done, called](QJsonObject const &r) {
            if (*called) return;
            *called = true;
            p->deleteLater();
            done(r);
        };
        QObject::connect(p, static_cast<void (QProcess::*)(int, QProcess::ExitStatus)>(&QProcess::finished), this, [p, finish](int, QProcess::ExitStatus) {
            QJsonObject r = QJsonDocument::fromJson(p->readAllStandardOutput()).object();
            finish(r.isEmpty() ? error_result("nickeldrop gave no answer.") : r);
        });
#if QT_VERSION >= QT_VERSION_CHECK(5, 6, 0)
        auto errorSignal = &QProcess::errorOccurred;
#else
        auto errorSignal = static_cast<void (QProcess::*)(QProcess::ProcessError)>(&QProcess::error);
#endif
        QObject::connect(p, errorSignal, this, [finish](QProcess::ProcessError e) {
            if (e == QProcess::FailedToStart) finish(error_result("nickeldrop didn't start."));
        });
        ndui::later(p, timeoutMs, [p] { p->kill(); });
        p->start();
    }

    // ---------------------------------------------------------------- background

    void tick() {
        if (QFileInfo::exists(ND_DIR "/mod-off")) return;
        if (pollProc) return;
        if (!wifiUp()) { wifiWasUp = false; return; }
        const bool cameUp = !wifiWasUp;
        wifiWasUp = true;
        const qint64 every = fast ? kFastPollMs : busy ? kBusyPollMs : kIdlePollMs;
        if (cameUp || now() - lastPoll > every) poll();
    }

    void poll() {
        if (!setUp()) return;
        lastPoll = now();
        run(QStringList() << "poll", [this](QJsonObject const &r) { handle(r); }, kPollTimeoutMs, &pollProc);
    }

    void handle(QJsonObject const &r) {
        if (!r.value("ok").toBool()) {
            nh_log("nickeldrop: %s", qPrintable(r.value("error").toString()));
            return; // offline and similar: try again later, quietly
        }
        const bool wasBusy = busy;
        busy = !r.value("downloading").toString().isEmpty() || r.value("files_waiting").toInt() > 0;
        fast = r.value("fast").toBool();

        QStringList added;
        for (const QJsonValue &v : r.value("added").toArray()) added << v.toString();
        if (!added.isEmpty()) {
            rescan_books();
            toast(added.size() == 1 ? "Book added" : QString("%1 books added").arg(added.size()),
                  added.size() == 1 ? added.first() : "In \"Sent from PC\"");
        }
        const QJsonArray problems = r.value("problems").toArray();
        if (!problems.isEmpty()) toast("Couldn't get something sent to this Kobo", problems.first().toString(), 6000);

        bool newLink = false;
        for (const QJsonValue &v : r.value("new_links").toArray()) {
            const QJsonObject o = v.toObject();
            links << Link{o.value("id").toString(), o.value("title").toString(), o.value("url").toString(),
                          o.value("from").toString(), o.value("left").toString()};
            newLink = true;
        }
        bool newRequest = false;
        for (const QJsonValue &v : r.value("requests").toArray()) {
            const QJsonObject o = v.toObject();
            const QString id = o.value("id").toString();
            if (id.isEmpty() || asked.contains(id)) continue;
            asked.insert(id);
            requests << Request{id, o.value("name").toString(), o.value("kind").toString(), o.value("country").toString()};
            newRequest = true;
        }
        if (screen && (newRequest || newLink || !added.isEmpty() || busy || wasBusy)) refresh();
        showNext();
    }

    // ---------------------------------------------------------------- notices

    void showNext() {
        if (popup) return;
        if (!requests.isEmpty()) showRequest(requests.takeFirst());
        else if (!links.isEmpty()) showLink(links.takeFirst());
    }

    void afterPopup(QDialog *d) {
        popup = d;
        QObject::connect(d, &QObject::destroyed, this, [this] { ndui::later(this, 500, [this] { showNext(); }); });
    }

    void openLink(Link const &link) {
        auto go = [this](QString const &address) {
            // After the notice or screen is gone, so the browser opens on a clean screen.
            ndui::later(this, 300, [address] {
                if (!open_browser(address)) toast("Couldn't open the browser", short_text(address, 120), 6000);
            });
        };
        run(QStringList() << "open-link" << link.id, [go](QJsonObject const &r) {
            if (!r.value("ok").toBool()) toast("Couldn't open the link", r.value("error").toString(), 6000);
            else go(r.value("url").toString());
        });
    }

    void showLink(Link const &link) {
        QStringList lines;
        lines << address_text(link.url);
        if (!link.from.isEmpty()) lines << "From " + link.from;
        if (!link.left.isEmpty()) lines << QString("Waits on the NickelDrop screen: %1.").arg(link.left);
        if (!links.isEmpty()) lines << QString("%1 more after this one.").arg(links.size());
        const QString title = link.title.trimmed().isEmpty() || link.title == link.url ? QString() : short_text(link.title, 160);
        afterPopup(ndui::notice(style(), host(), "Link sent to this Kobo", lines,
            {{"Later", nullptr}, // it stays waiting: on the NickelDrop screen, or "Open links sent from PC"
             {"Open", [this, link] { closeScreen(); openLink(link); }}}, title));
    }

    void answer(QString const &id, bool allow) {
        run(QStringList() << "approve" << id << (allow ? "yes" : "no"), [this, allow](QJsonObject const &r) {
            if (!r.value("ok").toBool()) toast("Couldn't answer the request", r.value("error").toString(), 6000);
            else toast(allow ? "Connected" : "Refused", allow ? "It can send to this Kobo now." : "It can't send to this Kobo.");
            if (allow && r.value("ok").toBool()) {
                code.clear();
                codeExpires = 0;
                onCodePage = false;
            }
            refresh();
        });
    }

    void showRequest(Request const &req) {
        QString who = kind_text(req.kind);
        who = "A " + who.left(1).toLower() + who.mid(1); // "A web browser"
        if (req.kind == "desktop" || req.kind == "pc" || req.kind == "other")
            who = req.kind == "pc" ? "A PC" : req.kind == "desktop" ? "The desktop app" : "An app";
        if (!req.country.isEmpty()) who += " in " + req.country;
        const QString id = req.id;
        afterPopup(ndui::notice(style(), host(), "Allow \"" + short_text(req.name, 60) + "\"?",
            {who + " typed this Kobo's code and wants to send to it.",
             "If that wasn't you, just now, refuse it."},
            {{"Refuse", [this, id] { answer(id, false); }},
             {"Allow", [this, id] { answer(id, true); }}}));
    }

    // ---------------------------------------------------------------- the NickelDrop screen

    void openScreen() {
        if (screen && screen->isVisible()) {
            screen->raise();
            return;
        }
        if (loading) return;
        loading = true;
        run(QStringList() << "manage", [this](QJsonObject const &r) {
            loading = false;
            if (!r.value("ok").toBool()) {
                toast("NickelDrop", r.value("error").toString(), 6000);
                return;
            }
            last = r;
            // A new window each time: a closed one may not repaint on 6.x (as NickelModManager found).
            ndui::Screen *s = new ndui::Screen(style(), "NickelDrop");
            s->setAttribute(Qt::WA_DeleteOnClose);
            QObject::connect(s->header->back, &QPushButton::clicked, this, [this] {
                if (onCodePage) {
                    onCodePage = false;
                    render();
                } else {
                    closeScreen();
                }
            });
            QObject::connect(s, &QObject::destroyed, this, [this] { codeTimer.stop(); });
            screen = s;
            onCodePage = false;
            render();
            s->showMaximized();
            s->raise();
            s->activateWindow();
        });
    }

    void closeScreen() {
        if (screen) screen->close();
    }

    // Asks nickeldrop again and redraws the screen, if it's open.
    void refresh() {
        if (!screen || loading) return;
        loading = true;
        run(QStringList() << "manage", [this](QJsonObject const &r) {
            loading = false;
            if (!screen) return;
            if (r.value("ok").toBool()) last = r;
            else toast("NickelDrop", r.value("error").toString(), 6000);
            render();
        });
    }

    void render() {
        if (!screen) return;
        if (onCodePage && codeValid()) renderCode();
        else {
            onCodePage = false;
            renderList();
        }
    }

    void renderList() {
        codeTimer.stop();
        const ndui::Style &st = style();
        screen->header->setTitle("NickelDrop");
        QWidget *body = screen->newBody();
        QVBoxLayout *col = new QVBoxLayout(body);
        col->setContentsMargins(0, 0, 0, 0);
        col->setSpacing(0);
        ndui::PagedList *list = new ndui::PagedList(st, body);
        col->addWidget(list, 1);

        const QJsonArray sessions = last.value("sessions").toArray();
        list->addRow(ndui::sectionLabel(st, QString("Connected (%1)").arg(sessions.size()), body, true));
        if (sessions.isEmpty()) {
            list->addRow(ndui::row(st, Icon::None, "Nothing can send to this Kobo yet",
                                   "Connect a browser or app below to start.", body).frame);
        }
        for (const QJsonValue &v : sessions) {
            const QJsonObject s = v.toObject();
            const QString id = s.value("id").toString(), name = s.value("name").toString();
            QString when = date_text(s.value("last_used").toDouble());
            when = when.isEmpty() ? "connected " + date_text(s.value("approved").toDouble()) : "last used " + when;
            ndui::Row r = ndui::row(st, kind_icon(s.value("kind").toString()), short_text(name, 60),
                                    kind_text(s.value("kind").toString()) + " · " + when, body);
            ndui::Button *remove = new ndui::Button("Remove", st, ndui::Kind::Outlined, r.frame, 26);
            r.buttons->addWidget(remove);
            QObject::connect(remove, &QPushButton::clicked, this, [this, id, name] { confirmRemove(id, name); });
            list->addRow(r.frame);
        }

        const QJsonArray pending = last.value("requests").toArray();
        if (!pending.isEmpty()) {
            list->addRow(ndui::sectionLabel(st, "Asking to connect", body));
            for (const QJsonValue &v : pending) {
                const QJsonObject s = v.toObject();
                const QString id = s.value("id").toString();
                asked.insert(id); // answered here, so no separate notice for it
                ndui::Row r = ndui::row(st, kind_icon(s.value("kind").toString()), short_text(s.value("name").toString(), 60),
                                        kind_text(s.value("kind").toString()), body);
                ndui::Button *refuse = new ndui::Button("Refuse", st, ndui::Kind::Outlined, r.frame, 26);
                ndui::Button *allow = new ndui::Button("Allow", st, ndui::Kind::Primary, r.frame, 26);
                r.buttons->addWidget(refuse);
                r.buttons->addWidget(allow);
                QObject::connect(refuse, &QPushButton::clicked, this, [this, refuse, id] { refuse->setEnabled(false); answer(id, false); });
                QObject::connect(allow, &QPushButton::clicked, this, [this, allow, id] { allow->setEnabled(false); answer(id, true); });
                list->addRow(r.frame);
            }
        }

        const QJsonArray waiting = last.value("links").toArray();
        if (!waiting.isEmpty()) {
            list->addRow(ndui::sectionLabel(st, QString("Links waiting (%1)").arg(waiting.size()), body));
            for (const QJsonValue &v : waiting) {
                const QJsonObject o = v.toObject();
                const Link link{o.value("id").toString(), o.value("title").toString(), o.value("url").toString(),
                                QString(), o.value("from").toString(), o.value("left").toString()};
                QString detail = address_text(link.url);
                if (!link.from.isEmpty()) detail += " · from " + link.from;
                if (!link.left.isEmpty()) detail += " · " + link.left;
                ndui::Row r = ndui::row(st, Icon::Link, short_text(link.title.isEmpty() ? link.url : link.title, 80), detail, body);
                ndui::Button *drop = new ndui::Button("Remove", st, ndui::Kind::Outlined, r.frame, 26);
                ndui::Button *open = new ndui::Button("Open", st, ndui::Kind::Primary, r.frame, 26);
                r.buttons->addWidget(drop);
                r.buttons->addWidget(open);
                QObject::connect(open, &QPushButton::clicked, this, [this, link] { closeScreen(); openLink(link); });
                QObject::connect(drop, &QPushButton::clicked, this, [this, drop, link] {
                    drop->setEnabled(false);
                    run(QStringList() << "drop-link" << link.id, [this](QJsonObject const &res) {
                        if (!res.value("ok").toBool()) toast("Couldn't remove it", res.value("error").toString(), 6000);
                        refresh();
                    });
                });
                list->addRow(r.frame);
            }
        }

        const QJsonArray files = last.value("files").toArray();
        if (!files.isEmpty()) {
            list->addRow(ndui::sectionLabel(st, "Books on their way", body));
            const QString current = last.value("downloading").toString();
            const bool working = last.value("working").toBool() || !current.isEmpty(); // downloads under way
            for (const QJsonValue &v : files) {
                const QJsonObject o = v.toObject();
                const QString name = o.value("name").toString();
                // While one downloads, the rest follow by themselves ("Next"); otherwise they wait
                // for the next check, or the Download button.
                QString detail = name == current ? QString("Downloading · %1%").arg(last.value("percent").toInt())
                               : working ? "Next" : "Waiting";
                if (!o.value("from").toString().isEmpty()) detail += " · from " + o.value("from").toString();
                if (name != current && !o.value("left").toString().isEmpty()) detail += " · " + o.value("left").toString();
                ndui::Row r = ndui::row(st, Icon::Book, short_text(name, 80), detail, body);
                if (!working) {
                    ndui::Button *get = new ndui::Button("Download", st, ndui::Kind::Primary, r.frame, 26);
                    r.buttons->addWidget(get);
                    QObject::connect(get, &QPushButton::clicked, this, [this, get] {
                        get->setEnabled(false);
                        run(QStringList() << "download", [this](QJsonObject const &res) {
                            if (!res.value("ok").toBool()) toast("Couldn't start the download", res.value("error").toString(), 6000);
                            busy = true; // check again soon, to show the book once it's in
                            refresh();
                        });
                    });
                }
                list->addRow(r.frame);
            }
        }

        // The footer: connect, and which relay.
        QFrame *footer = new QFrame(body);
        footer->setObjectName("ndFooter");
        footer->setStyleSheet("QFrame#ndFooter { border: none; border-top: 1px solid black; background: white; }");
        QVBoxLayout *f = new QVBoxLayout(footer);
        f->setContentsMargins(st.px(36), st.px(28), st.px(36), st.px(24));
        f->setSpacing(st.px(14));
        const bool showing = codeValid();
        ndui::Button *connect = new ndui::Button(
            showing ? QString("Show the code (%1 min left)").arg(minutesLeft()) : QString("Connect a browser or app"),
            st, ndui::Kind::Primary, footer, 32);
        connect->setGlyph(showing ? Icon::Key : Icon::Plus);
        connect->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        f->addWidget(connect);
        QLabel *relay = ndui::text(st, "Relay: " + QUrl(last.value("relay").toString()).host(), 22, footer);
        relay->setAlignment(Qt::AlignHCenter);
        f->addWidget(relay);
        col->addWidget(footer);
        QObject::connect(connect, &QPushButton::clicked, this, [this, connect] {
            if (codeValid()) {
                onCodePage = true;
                render();
                return;
            }
            connect->setEnabled(false);
            connect->setText("Getting a code...");
            run(QStringList() << "code", [this](QJsonObject const &res) {
                if (!res.value("ok").toBool()) {
                    toast("Couldn't get a code", res.value("error").toString(), 6000);
                    render();
                    return;
                }
                code = res.value("code").toString();
                codeExpires = now() + qint64(res.value("seconds").toInt()) * 1000;
                fast = true;
                lastPoll = now(); // the first look in 5 seconds
                onCodePage = true;
                render();
            });
        });
    }

    int minutesLeft() const { return qMax(1, int((codeExpires - now() + 59999) / 60000)); }

    QString minutesText() const {
        const int m = minutesLeft();
        return QString("Works once · %1 minute%2 left").arg(m).arg(m == 1 ? "" : "s");
    }

    void renderCode() {
        const ndui::Style &st = style();
        screen->header->setTitle("Connect a browser or app");
        QWidget *body = screen->newBody();
        QVBoxLayout *col = new QVBoxLayout(body);
        col->setContentsMargins(0, 0, 0, 0);
        col->setSpacing(0);

        QWidget *page = new QWidget(body); // the text keeps side margins; the footer runs edge to edge
        QVBoxLayout *inner = new QVBoxLayout(page);
        inner->setContentsMargins(st.px(56), st.px(64), st.px(56), st.px(32));
        inner->setSpacing(st.px(28));
        QLabel *intro = ndui::text(st, "Type this code in the browser or app you want to connect", 30, page);
        intro->setAlignment(Qt::AlignHCenter);
        inner->addWidget(intro);
        QLabel *big = new QLabel(code, page);
        big->setFont(st.font(104, true));
        big->setAlignment(Qt::AlignCenter);
        big->setStyleSheet(QString("QLabel { border: %1px solid black; padding: %2px; background: white; color: black; }")
                               .arg(qMax(2, st.px(3))).arg(st.px(32)));
        inner->addWidget(big);
        QLabel *minutes = ndui::text(st, minutesText(), 28, page);
        minutes->setAlignment(Qt::AlignHCenter);
        inner->addWidget(minutes);
        minutesLabel = minutes;
        inner->addSpacing(st.px(24));
        const QStringList steps = {
            "Open NickelDrop in the browser or app, and choose to connect with a code.",
            "Type the code.",
            "This Kobo asks you to allow it. Nothing connects without that."};
        for (int i = 0; i < steps.size(); ++i) {
            QHBoxLayout *h = new QHBoxLayout();
            h->setSpacing(st.px(20));
            QLabel *n = ndui::text(st, QString::number(i + 1), 30, page, true);
            n->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Preferred);
            h->addWidget(n, 0, Qt::AlignTop);
            h->addWidget(ndui::text(st, steps[i], 28, page), 1);
            inner->addLayout(h);
        }
        inner->addStretch(1);
        col->addWidget(page, 1);

        QFrame *footer = new QFrame(body);
        footer->setObjectName("ndFooter");
        footer->setStyleSheet("QFrame#ndFooter { border: none; border-top: 1px solid black; background: white; }");
        QVBoxLayout *f = new QVBoxLayout(footer);
        f->setContentsMargins(st.px(36), st.px(28), st.px(36), st.px(28));
        ndui::Button *cancel = new ndui::Button("Cancel code", st, ndui::Kind::Outlined, footer, 32);
        cancel->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        f->addWidget(cancel);
        col->addWidget(footer);

        QObject::connect(cancel, &QPushButton::clicked, this, [this, cancel] {
            cancel->setEnabled(false);
            run(QStringList() << "cancel-code", [this](QJsonObject const &) {
                code.clear();
                codeExpires = 0;
                fast = false;
                onCodePage = false;
                refresh();
            });
        });
        codeTimer.start();
    }

    // While the code page is up: the minutes left, and back to the list once it has run out.
    void codeTick() {
        if (!screen || !onCodePage) { codeTimer.stop(); return; }
        if (!codeValid()) {
            code.clear();
            onCodePage = false;
            refresh();
            return;
        }
        if (minutesLabel && minutesLabel->text() != minutesText()) minutesLabel->setText(minutesText());
    }

    void confirmRemove(QString const &id, QString const &name) {
        ndui::notice(style(), host(), "Remove \"" + short_text(name, 60) + "\"?",
            {"It won't be able to send to this Kobo anymore. To connect it again, make a new code."},
            {{"Cancel", nullptr},
             {"Remove", [this, id] {
                 run(QStringList() << "remove" << id, [this](QJsonObject const &res) {
                     if (!res.value("ok").toBool()) toast("Couldn't remove it", res.value("error").toString(), 6000);
                     refresh();
                 });
             }}});
    }
};

// Tells the web installer which version is installed, and on which firmware (a full firmware
// update removes the mod, and the installer can then offer it again).
static void write_marker() {
    QString firmware;
    QFile v("/mnt/onboard/.kobo/version");
    if (v.open(QIODevice::ReadOnly)) {
        const QList<QByteArray> parts = v.readAll().trimmed().split(',');
        if (parts.size() > 2) firmware = QString::fromLatin1(parts.at(2));
        v.close();
    }
    QFile m(ND_DIR "/mod-installed");
    const QByteArray want = QStringLiteral("%1 %2\n").arg(QStringLiteral(NICKELDROP_VERSION), firmware).toUtf8();
    if (m.open(QIODevice::ReadOnly)) {
        if (m.readAll() == want) return;
        m.close();
    }
    if (m.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        m.write(want);
        m.close();
    }
}

// Starts the mod on the application's thread.
class Starter : public QObject {
public:
    bool event(QEvent *e) override {
        if (e->type() != QEvent::User) return QObject::event(e);
        new NickelDrop(QCoreApplication::instance());
        deleteLater();
        return true;
    }
};

static int nickeldrop_init() {
    for (struct nh_dlsym *s = NickelDropDlsym; s->name; ++s) {
        if (*s->out && !in_executable_memory(*s->out)) {
            nh_log("not using %s: outside executable memory", s->name);
            *s->out = nullptr;
        }
    }
    nh_log("rescan %s, toast %s, browser %s",
           PlugWorkflowManager_sync ? "yes" : "no",
           MainWindowController_toast ? "yes" : "no",
           (BrowserWorkflowManager_openBrowser || BrowserWorkflowManager_openBrowserQt6) ? "yes" : "no");

    write_marker();

    // In 0.1.0 the library was libnickeldrop.so; it's libNickelDrop.so now, so mod managers
    // show the name properly. Installing over the old one leaves it there, and both would load
    // at every start: remove the old one (it still runs this once, which is harmless, as both
    // share nickeldrop's state and each book and link is reported once).
    // NickelHook's failsafe may have the old one parked one folder up while it starts, and
    // moves it back afterwards: remove the parked copy first, so there's nothing to move back.
    const char *old_files[] = {"/usr/local/Kobo/libnickeldrop.so.failsafe",
                               "/usr/local/Kobo/imageformats/libnickeldrop.so"};
    for (const char *old_file : old_files) {
        if (access(old_file, F_OK) == 0)
            nh_log("removing the old library %s: %s", old_file, nh_delete_file(old_file) ? "done" : "failed");
    }

    // NickelHook starts mods while Qt loads plugins, which may not be on the main thread and
    // may be before the event loop runs. So only post the start to the application's thread.
    QCoreApplication *app = QCoreApplication::instance();
    if (!app) {
        nh_log("no application yet, not starting");
        return 0; // not an error: Nickel carries on, the mod just stays idle
    }
    // A posted event runs on the application's thread once its event loop does (Qt 5.2 has no
    // functor form of invokeMethod).
    Starter *starter = new Starter();
    starter->moveToThread(app->thread());
    QCoreApplication::postEvent(starter, new QEvent(QEvent::User));
    return 0;
}
