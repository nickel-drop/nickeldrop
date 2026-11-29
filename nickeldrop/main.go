// nickeldrop: collects books and links sent to a Kobo running its own reading app (Nickel),
// through the relay. The NickelDrop add-on (mod/) runs it: "nickeldrop poll" now and then
// while Wi-Fi is on, and the other commands (commands.go) for its screen. It answers in JSON.
// Big downloads carry on in the background, in a second copy of this program ("nickeldrop
// worker"), and the next poll reports them.
//
// Layout on the Kobo (all on the user partition, so firmware updates leave it alone):
//
//	.adds/nickeldrop/nickeldrop  this program
//	.adds/nickeldrop/setup.json, device.json  the Kobo's own account on a relay (device.go)
//	.adds/nickeldrop/state/        status of downloads, links, partial files, log
//	.adds/nickeldrop/state/links_seen.json  links the mod has already shown
//	Sent from PC/              where books are saved; Nickel adds them to the library
//
// The account is set up by the web installer (https://nickel-drop.github.io/install.html).
package main

import (
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"math"
	"net"
	"net/http"
	"net/url"
	"os"
	"os/exec"
	"path/filepath"
	"strings"
	"time"

	_ "golang.org/x/crypto/x509roots/fallback" // certificates to check the relay with, if the Kobo has none
)

const (
	version    = "0.4.6"
	userAgent  = "NickelDrop/" + version
	booksDir   = "Sent from PC"
	staleAfter = 15 * time.Minute // a worker that hasn't written its status for this long is gone

	downloadTimeout = 30 * time.Minute
)

type item struct {
	ID    json.Number `json:"id"`
	Kind  string      `json:"kind"`
	Name  string      `json:"name"`
	Size  int64       `json:"size"`
	URL   string      `json:"url"`
	Title string      `json:"title"`
	From  string      `json:"from"` // the sender's name
	// A link to save as an article (an EPUB made on the Kobo) instead of opening it (article.go).
	Article bool `json:"article"`
	// When the relay removes it if it isn't collected (Unix milliseconds).
	Expires int64 `json:"expires"`
}

// left is how long it waits on the relay, as the NickelDrop screen shows it ("5 h left"), or ""
// when the relay doesn't say.
func (it item) left() string {
	if it.Expires == 0 {
		return ""
	}
	m := int(math.Round(float64(time.UnixMilli(it.Expires).Sub(time.Now())) / float64(time.Minute)))
	switch {
	case m < 1:
		return "less than a minute left"
	case m < 60:
		return fmt.Sprintf("%d min left", m)
	case m < 180 && m%60 != 0:
		return fmt.Sprintf("%d h %d min left", m/60, m%60)
	default:
		return fmt.Sprintf("%d h left", int(math.Round(float64(m)/60)))
	}
}

type status struct {
	Running  bool      `json:"running"`
	Updated  time.Time `json:"updated"`
	Current  string    `json:"current"`
	Got      int64     `json:"got"`
	Size     int64     `json:"size"`
	Done     []string  `json:"done"`     // saved since a poll last reported them
	Problems []string  `json:"problems"` // likewise
}

var (
	home    string // .adds/nickeldrop
	onboard string // the Kobo's user storage (/mnt/onboard)
	state   string
)

func main() {
	exe, err := os.Executable()
	if err != nil {
		fail(err)
	}
	home = filepath.Dir(exe)
	if h := os.Getenv("NICKELDROP_HOME"); h != "" { // for testing on a PC
		home = h
	}
	onboard = filepath.Clean(filepath.Join(home, "..", ".."))
	state = filepath.Join(home, "state")
	_ = os.MkdirAll(state, 0o755)
	// For the web installer, which shows whether there's an update (written only when it changes).
	if b, _ := os.ReadFile(filepath.Join(home, "version")); strings.TrimSpace(string(b)) != version {
		_ = os.WriteFile(filepath.Join(home, "version"), []byte(version+"\n"), 0o644)
	}
	followMovedRelay()

	cmd, args := "", []string{}
	if len(os.Args) > 1 {
		cmd, args = os.Args[1], os.Args[2:]
	}
	switch cmd {
	case "worker":
		worker()
	case "poll": // used by the NickelDrop mod (mod/), which shows the result itself
		out, _ := json.Marshal(poll())
		fmt.Println(string(out))
	case "version":
		fmt.Println("nickeldrop", version)
	case "article": // <url> [out.epub]: makes an article's EPUB here, for testing
		if len(args) < 1 {
			fail(errors.New("usage: nickeldrop article <url> [out.epub]"))
		}
		out := ""
		if len(args) > 1 {
			out = args[1]
		}
		if err := articleCommand(args[0], out); err != nil {
			fail(err)
		}
	default:
		if !command(cmd, args) {
			fmt.Println("usage: nickeldrop [poll | version | code | cancel-code | manage |\n" +
				"  approve <session> yes|no | remove <session> | open-link <ref> | drop-link <ref>]")
			os.Exit(2)
		}
	}
}

func fail(err error) {
	printErr(err)
	os.Exit(1)
}

// ------------------------------------------------------------------ talking to the relay

var client = &http.Client{Timeout: 30 * time.Second}

func explain(err error) error {
	msg := err.Error()
	switch {
	case strings.Contains(msg, "certificate has expired or is not yet valid"):
		return errors.New("the Kobo's clock seems to be wrong, so it can't check the relay's certificate. Set the date and time in the Kobo's settings.")
	case strings.Contains(msg, "x509") || strings.Contains(msg, "certificate"):
		return errors.New("the relay couldn't prove who it is, so the Kobo didn't connect. On a public Wi-Fi with a sign-in page, sign in first.")
	case strings.Contains(msg, "no such host") || strings.Contains(msg, "network is unreachable") ||
		strings.Contains(msg, "connection refused") || strings.Contains(msg, "i/o timeout"):
		return errors.New("no internet connection. Turn on Wi-Fi and try again.")
	}
	return err
}

// Wi-Fi may have only just connected: wait a little.
func waitForNetwork(address string, until time.Time) {
	u, err := url.Parse(address)
	if err != nil {
		return
	}
	for time.Now().Before(until) {
		if _, err := net.LookupHost(u.Hostname()); err == nil {
			return
		}
		time.Sleep(400 * time.Millisecond)
	}
}

// ------------------------------------------------------------------ the account

type accounts struct {
	dev    *deviceConf // from the web installer, if set up
	devErr error       // other than errNoDevice
}

func sources() accounts {
	var a accounts
	if d, err := loadDevice(); err == nil {
		a.dev = d
	} else if err != errNoDevice {
		a.devErr = err
	}
	return a
}

func (a accounts) none() bool {
	return a.dev == nil && a.devErr == nil
}

func (a accounts) firstRelay() string {
	if a.dev != nil {
		return a.dev.Relay
	}
	return ""
}

const notSetUp = "this Kobo isn't set up yet. Set up NickelDrop from the web installer: nickel-drop.github.io"

// listAll collects what's waiting.
func (a accounts) listAll() ([]item, []error, bool) {
	answered := false
	var items []item
	var errs []error
	if a.devErr != nil {
		errs = append(errs, a.devErr)
	}
	if a.dev != nil {
		if got, err := a.dev.list(); err == nil {
			answered = true
			items = append(items, got...)
		} else {
			errs = append(errs, err)
		}
	}
	if a.none() {
		errs = append(errs, errors.New(notSetUp))
	}
	return items, errs, answered
}

func (a accounts) take(it item) (*http.Response, error) {
	if a.dev == nil {
		return nil, errors.New(notSetUp)
	}
	return a.dev.take(it.ID, false)
}

// ref names an item for the mod: "d:<number>".
func (it item) ref() string {
	return "d:" + it.ID.String()
}

func joinErrors(errs []error) string {
	var parts []string
	for _, e := range errs {
		parts = append(parts, e.Error())
	}
	return strings.Join(parts, " Also: ")
}

// ------------------------------------------------------------------ for the mod

type pollLink struct {
	ID    string `json:"id"` // a ref, "d:12": "nickeldrop open-link <ref>" opens it
	Title string `json:"title"`
	URL   string `json:"url"`
	From  string `json:"from,omitempty"`
	Left  string `json:"left,omitempty"` // how long it waits on the relay ("5 h left")
}

type pollResult struct {
	OK          bool       `json:"ok"`
	Error       string     `json:"error,omitempty"`
	NotSetUp    bool       `json:"not_set_up,omitempty"`
	NewLinks    []pollLink `json:"new_links"`   // not reported by an earlier poll
	Links       int        `json:"links"`       // all links waiting
	Added       []string   `json:"added"`       // books saved since the last report
	Problems    []string   `json:"problems"`    // likewise
	Downloading string     `json:"downloading"` // the book being downloaded now, if any
	Percent     int        `json:"percent"`
	Waiting     int        `json:"files_waiting"` // books still on the relay
	Requests    []session  `json:"requests"`      // browsers or apps asking to connect (after a code)
	Fast        bool       `json:"fast"`          // a code is out: look again soon
	Device      bool       `json:"device"`        // set up from the web installer
}

// poll is what the mod runs in the background: one quick look, never waiting for downloads
// (the worker does those, and the next poll reports them). Each link is reported once.
func poll() pollResult {
	r := pollResult{NewLinks: []pollLink{}, Added: []string{}, Problems: []string{}, Requests: []session{}}
	a := sources()
	if a.none() {
		r.Error, r.NotSetUp = notSetUp, true
		return r
	}
	waitForNetwork(a.firstRelay(), time.Now().Add(3*time.Second))
	a = sources()
	items, errs, answered := a.listAll()
	if len(errs) > 0 {
		r.Error = joinErrors(errs)
		if !answered {
			return r
		}
	}
	r.OK = true
	r.Device = a.dev != nil
	removeOldMenu()
	if a.dev != nil && codeAge() < 10*time.Minute { // requests only come after a code
		if _, pending, err := a.dev.sessions(); err == nil {
			r.Requests = pending
		}
		r.Fast = codeAge() < 5*time.Minute || len(r.Requests) > 0
	}

	seenPath := filepath.Join(state, "links_seen.json")
	var seen []string
	if data, err := os.ReadFile(seenPath); err == nil {
		_ = json.Unmarshal(data, &seen)
	}
	was := map[string]bool{}
	for _, id := range seen {
		was[id] = true
	}
	var still []string // links that left the relay are forgotten
	failed := articlesFailed()
	for _, it := range items {
		if it.wantsArticle(failed) { // the worker saves it as a book
			r.Waiting++
			continue
		}
		if it.Kind == "link" {
			id := it.ref()
			r.Links++
			still = append(still, id)
			if !was[id] {
				r.NewLinks = append(r.NewLinks, pollLink{ID: id, Title: it.Title, URL: it.URL, From: it.From, Left: it.left()})
			}
			continue
		}
		r.Waiting++
	}
	if len(errs) > 0 { // if the relay didn't answer, the links aren't forgotten
		for _, id := range seen {
			if !containsString(still, id) {
				still = append(still, id)
			}
		}
	}
	if len(still) != len(seen) || len(r.NewLinks) > 0 {
		_ = writeJSON(seenPath, still)
	}

	if r.Waiting > 0 && !workerRunning() {
		startWorker()
	}
	if workerRunning() {
		st := readStatus()
		r.Downloading = st.Current
		if st.Size > 0 {
			r.Percent = int(st.Got * 100 / st.Size)
		}
	}
	r.Added, r.Problems = takeReports()
	if r.Added == nil {
		r.Added = []string{}
	}
	if r.Problems == nil {
		r.Problems = []string{}
	}
	return r
}

func containsString(list []string, s string) bool {
	for _, x := range list {
		if x == s {
			return true
		}
	}
	return false
}

func firstOf(a, b string) string {
	if strings.TrimSpace(a) != "" {
		return a
	}
	return b
}

// ------------------------------------------------------------------ the background download

func workerRunning() bool {
	info, err := os.Stat(filepath.Join(state, "worker.lock"))
	return err == nil && time.Since(info.ModTime()) < staleAfter
}

func startWorker() {
	exe, _ := os.Executable()
	logf, _ := os.OpenFile(filepath.Join(state, "worker.log"), os.O_CREATE|os.O_WRONLY|os.O_TRUNC, 0o644)
	cmd := exec.Command(exe, "worker")
	cmd.Env = os.Environ()
	cmd.Stdout, cmd.Stderr = logf, logf
	detach(cmd) // its own session, so it keeps going after the poll that started it ends
	// The lock first, so the next poll sees the worker as running at once.
	_ = os.WriteFile(filepath.Join(state, "worker.lock"), []byte("starting"), 0o644)
	if err := cmd.Start(); err != nil {
		_ = os.Remove(filepath.Join(state, "worker.lock"))
		addProblem("couldn't start the download: " + err.Error())
	}
}

func worker() {
	lock := filepath.Join(state, "worker.lock")
	_ = os.WriteFile(lock, []byte(fmt.Sprint(os.Getpid())), 0o644)
	defer os.Remove(lock)
	a := sources()
	items, errs, answered := a.listAll()
	if !answered { // otherwise poll says what went wrong with the other account
		for _, e := range errs {
			addProblem(e.Error())
		}
	}
	dir := filepath.Join(onboard, booksDir)
	_ = os.MkdirAll(dir, 0o755)
	failed := articlesFailed()
	for _, it := range items {
		if it.wantsArticle(failed) {
			name, err := saveArticle(a, it, dir)
			if err != nil {
				title := firstOf(it.Title, it.URL)
				if errors.Is(err, errRetry) {
					addProblem(fmt.Sprintf("%s: %s", title, err))
				} else {
					// Not lost: from now on it's offered as a link, to open in the browser.
					markArticleFailed(it.ref())
					addProblem(fmt.Sprintf("Couldn't save \"%s\" as an article: %s. It's waiting as a link instead.", title, err))
				}
				continue
			}
			updateStatus(func(s *status) { s.Done = append(s.Done, name); s.Current = "" })
			continue
		}
		if it.Kind != "file" {
			continue
		}
		name, err := download(a, it, dir, lock)
		if err != nil {
			addProblem(fmt.Sprintf("%s: %s", it.Name, err))
			continue
		}
		updateStatus(func(s *status) { s.Done = append(s.Done, name); s.Current = "" })
	}
	updateStatus(func(s *status) { s.Running = false; s.Current = "" })
}

func download(a accounts, it item, dir, lock string) (string, error) {
	updateStatus(func(s *status) { s.Running, s.Current, s.Got, s.Size = true, it.Name, 0, it.Size })
	res, err := a.take(it)
	if err != nil {
		return "", err
	}
	defer res.Body.Close()
	name := safeName(it.Name)
	sent := firstOf(res.Header.Get("X-ND-Filename"), res.Header.Get("X-RB-Filename"))
	if n, err := url.QueryUnescape(sent); err == nil && n != "" {
		name = safeName(n)
	}
	// Into the hidden state folder first: Nickel only sees the book once it's complete.
	part := filepath.Join(state, "download.part")
	f, err := os.Create(part)
	if err != nil {
		return "", err
	}
	buf := make([]byte, 256<<10)
	var got int64
	lastWrite := time.Now()
	for {
		n, rerr := res.Body.Read(buf)
		if n > 0 {
			if _, werr := f.Write(buf[:n]); werr != nil {
				f.Close()
				return "", werr
			}
			got += int64(n)
			if time.Since(lastWrite) > time.Second {
				lastWrite = time.Now()
				g := got
				updateStatus(func(s *status) { s.Got = g })
				_ = os.Chtimes(lock, time.Now(), time.Now())
			}
		}
		if rerr == io.EOF {
			break
		}
		if rerr != nil {
			f.Close()
			return "", fmt.Errorf("the download broke off (%v); it stays on the relay, try again", rerr)
		}
	}
	if err := f.Close(); err != nil {
		return "", err
	}
	if it.Size > 0 && got != it.Size {
		return "", fmt.Errorf("only %d of %d bytes arrived; it stays on the relay, try again", got, it.Size)
	}
	dest := uniquePath(dir, name)
	if err := os.Rename(part, dest); err != nil {
		return "", err
	}
	return filepath.Base(dest), nil
}

// FAT (the Kobo's storage) doesn't allow some characters in file names.
func safeName(name string) string {
	name = strings.Map(func(r rune) rune {
		if r < 32 || strings.ContainsRune(`\/:*?"<>|`, r) {
			return '_'
		}
		return r
	}, filepath.Base(name))
	name = strings.Trim(name, " .")
	if name == "" {
		name = "file"
	}
	if r := []rune(name); len(r) > 150 {
		ext := filepath.Ext(name)
		name = string([]rune(strings.TrimSuffix(name, ext))[:150-len([]rune(ext))]) + ext
	}
	return name
}

func uniquePath(dir, name string) string {
	ext := filepath.Ext(name)
	if strings.HasSuffix(strings.ToLower(name), ".kepub.epub") {
		ext = name[len(name)-len(".kepub.epub"):]
	}
	stem := strings.TrimSuffix(name, ext)
	p := filepath.Join(dir, name)
	for n := 2; ; n++ {
		if _, err := os.Stat(p); errors.Is(err, os.ErrNotExist) {
			return p
		}
		p = filepath.Join(dir, fmt.Sprintf("%s (%d)%s", stem, n, ext))
	}
}

// ------------------------------------------------------------------ status, shared by both copies

func readStatus() status {
	var s status
	data, err := os.ReadFile(filepath.Join(state, "status.json"))
	if err == nil {
		_ = json.Unmarshal(data, &s)
	}
	return s
}

func writeJSON(path string, v any) error {
	data, _ := json.MarshalIndent(v, "", " ")
	tmp := path + ".tmp"
	if err := os.WriteFile(tmp, data, 0o644); err != nil {
		return err
	}
	return os.Rename(tmp, path)
}

func updateStatus(change func(*status)) {
	s := readStatus()
	change(&s)
	s.Updated = time.Now()
	_ = writeJSON(filepath.Join(state, "status.json"), s)
}

func addProblem(p string) {
	updateStatus(func(s *status) { s.Problems = append(s.Problems, p) })
}

// What finished (or failed) since a poll last said so; reporting clears it.
func takeReports() ([]string, []string) {
	var done, problems []string
	updateStatus(func(s *status) {
		done, problems = s.Done, s.Problems
		s.Done, s.Problems = nil, nil
	})
	return done, problems
}

// ------------------------------------------------------------------ clean-up

// removeOldMenu deletes the NickelMenu items earlier versions made (NickelDrop now works only
// through its add-on). NickelMenu itself, if the Kobo has it, is left alone.
func removeOldMenu() {
	nm := filepath.Join(onboard, ".adds", "nm")
	for _, name := range []string{"nickeldrop", "rbsync", "rbsync_links"} {
		_ = os.Remove(filepath.Join(nm, name))
	}
}

// movedRelays maps old relay addresses to new ones. The official relay moved, and its old address
// no longer answers; the relay and its data are the same, so saved settings just follow it.
var movedRelays = map[string]string{
	"https://remote-browser-relay.blobcat.workers.dev": "https://nickeldrop-relay.blobcat.workers.dev",
}

// followMovedRelay rewrites an old relay address in setup.json and device.json.
func followMovedRelay() {
	for _, name := range []string{"setup.json", "device.json"} {
		path := filepath.Join(home, name)
		data, err := os.ReadFile(path)
		if err != nil {
			continue
		}
		text := string(data)
		for old, new := range movedRelays {
			// As a JSON string value: the address alone, or followed by a path.
			text = strings.ReplaceAll(text, `"`+old+`"`, `"`+new+`"`)
			text = strings.ReplaceAll(text, `"`+old+`/`, `"`+new+`/`)
		}
		if text != string(data) {
			tmp := path + ".tmp"
			if os.WriteFile(tmp, []byte(text), 0o600) == nil {
				_ = os.Rename(tmp, path)
			}
		}
	}
}
