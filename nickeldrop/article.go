package main

// Links sent "as an article": the Kobo fetches the page itself, keeps the readable part (Mozilla's
// Readability, in Go), and saves it as an EPUB in the library, with its pictures. The page never
// passes through the relay, which only carries the link.
//
// If the page can't be had or has no article in it, the link isn't lost: it's remembered in
// state/articles_failed.json, and from then on it's offered like any other link (Open / Later).

import (
	"archive/zip"
	"bytes"
	"crypto/rand"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"net/http"
	"net/url"
	"os"
	"path/filepath"
	"strings"
	"time"
	"unicode/utf8"

	readability "github.com/go-shiori/go-readability"
	nethtml "golang.org/x/net/html"
	"golang.org/x/net/html/charset"
)

const (
	articleTimeout  = 40 * time.Second
	maxPageBytes    = 8 << 20
	maxImages       = 40
	maxImageBytes   = 5 << 20
	maxImagesBytes  = 25 << 20
	articleAgent    = "Mozilla/5.0 (Linux; armv7l; Kobo) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/124.0 Safari/537.36 NickelDrop/" + version
	articlesFailedF = "articles_failed.json"
)

var articleClient = &http.Client{Timeout: articleTimeout}

// errRetry: the article was made but the link couldn't be taken off the relay; try again later.
var errRetry = errors.New("retry")

// ------------------------------------------------------------------ links that couldn't be made into articles

func articlesFailed() map[string]bool {
	var refs []string
	if data, err := os.ReadFile(filepath.Join(state, articlesFailedF)); err == nil {
		_ = json.Unmarshal(data, &refs)
	}
	m := map[string]bool{}
	for _, r := range refs {
		m[r] = true
	}
	return m
}

func markArticleFailed(ref string) {
	m := articlesFailed()
	m[ref] = true
	refs := make([]string, 0, len(m))
	for r := range m {
		refs = append(refs, r)
	}
	if len(refs) > 200 { // old ones are long gone from the relay
		refs = refs[len(refs)-200:]
	}
	_ = writeJSON(filepath.Join(state, articlesFailedF), refs)
}

// wantsArticle: a link to save as an article, that hasn't failed already.
func (it item) wantsArticle(failed map[string]bool) bool {
	return it.Kind == "link" && it.Article && !failed[it.ref()]
}

// saveArticle makes the EPUB, then takes the link off the relay. Returns the book's file name.
func saveArticle(a accounts, it item, dir string) (string, error) {
	title := firstOf(it.Title, it.URL)
	updateStatus(func(s *status) { s.Running, s.Current, s.Got, s.Size = true, title, 0, 0 })
	book, name, err := makeArticle(it.URL, it.Title)
	if err != nil {
		return "", err
	}
	part := filepath.Join(state, "article.part")
	if err := os.WriteFile(part, book, 0o644); err != nil {
		return "", err
	}
	res, err := a.take(it)
	if err != nil {
		_ = os.Remove(part)
		return "", fmt.Errorf("%w: %v", errRetry, err)
	}
	res.Body.Close()
	dest := uniquePath(dir, name)
	if err := os.Rename(part, dest); err != nil {
		return "", err
	}
	return filepath.Base(dest), nil
}

// ------------------------------------------------------------------ the page

func makeArticle(pageURL, sentTitle string) ([]byte, string, error) {
	u, err := url.Parse(pageURL)
	if err != nil || (u.Scheme != "http" && u.Scheme != "https") {
		return nil, "", errors.New("that isn't a web address")
	}
	req, _ := http.NewRequest("GET", pageURL, nil)
	req.Header.Set("User-Agent", articleAgent)
	req.Header.Set("Accept", "text/html,application/xhtml+xml;q=0.9,*/*;q=0.5")
	res, err := articleClient.Do(req)
	if err != nil {
		return nil, "", fmt.Errorf("couldn't load the page (%v)", explain(err))
	}
	defer res.Body.Close()
	if res.StatusCode != http.StatusOK {
		return nil, "", fmt.Errorf("the site answered %s", res.Status)
	}
	ct := res.Header.Get("Content-Type")
	if !strings.Contains(strings.ToLower(ct), "html") {
		return nil, "", errors.New("it isn't a web page")
	}
	body, err := charset.NewReader(io.LimitReader(res.Body, maxPageBytes), ct)
	if err != nil {
		body = io.LimitReader(res.Body, maxPageBytes)
	}
	final := u
	if res.Request != nil && res.Request.URL != nil {
		final = res.Request.URL // after redirects
	}
	art, err := readability.FromReader(body, final)
	if err != nil || art.Node == nil || art.Length < 200 {
		return nil, "", errors.New("there's no article on that page to save (it may need a sign-in, or JavaScript)")
	}
	title := strings.TrimSpace(firstOf(art.Title, sentTitle))
	if title == "" || title == pageURL {
		title = final.Hostname()
	}
	book, err := buildEPUB(art, title, final)
	if err != nil {
		return nil, "", err
	}
	name := safeName(title)
	if len(name) > 120 {
		name = strings.TrimSpace(name[:120])
		for !utf8.ValidString(name) {
			name = name[:len(name)-1]
		}
	}
	return book, name + ".epub", nil
}

// ------------------------------------------------------------------ XHTML from the article

// Tags kept as they are; others are unwrapped (their content stays) or dropped with their content.
var keepTags = map[string]bool{
	"p": true, "h1": true, "h2": true, "h3": true, "h4": true, "h5": true, "h6": true, "ul": true, "ol": true, "li": true,
	"blockquote": true, "pre": true, "code": true, "em": true, "strong": true, "b": true, "i": true, "u": true, "s": true,
	"a": true, "img": true, "br": true, "hr": true, "sup": true, "sub": true, "small": true, "q": true, "cite": true,
	"figure": true, "figcaption": true, "table": true, "thead": true, "tbody": true, "tfoot": true, "tr": true, "td": true,
	"th": true, "caption": true, "dl": true, "dt": true, "dd": true, "abbr": true, "mark": true, "del": true, "ins": true,
}
var blockAsDiv = map[string]bool{"div": true, "section": true, "article": true, "main": true, "header": true, "footer": true, "aside": true, "details": true, "summary": true}
var dropTags = map[string]bool{"script": true, "style": true, "iframe": true, "form": true, "input": true, "button": true, "svg": true,
	"noscript": true, "object": true, "embed": true, "video": true, "audio": true, "canvas": true, "select": true, "textarea": true,
	"source": true, "template": true, "link": true, "meta": true, "nav": true}
var voidTags = map[string]bool{"br": true, "hr": true, "img": true}

type epubImage struct {
	name, mime string
	data       []byte
}

type writer struct {
	b      strings.Builder
	base   *url.URL
	images []epubImage
	total  int
	seen   map[string]string // image URL -> its name in the book ("" if it couldn't be had)
}

// xmlText escapes text for XHTML and drops characters XML doesn't allow.
func xmlText(s string, attr bool) string {
	var b strings.Builder
	for _, r := range s {
		switch {
		case r == '&':
			b.WriteString("&amp;")
		case r == '<':
			b.WriteString("&lt;")
		case r == '>':
			b.WriteString("&gt;")
		case r == '"' && attr:
			b.WriteString("&quot;")
		case r == '\t' || r == '\n' || r == '\r' || (r >= 0x20 && r < 0xD800) || (r >= 0xE000 && r < 0xFFFE) || r >= 0x10000:
			if r == utf8.RuneError {
				continue
			}
			b.WriteRune(r)
		}
	}
	return b.String()
}

func attrOf(n *nethtml.Node, key string) string {
	for _, a := range n.Attr {
		if a.Namespace == "" && strings.EqualFold(a.Key, key) {
			return a.Val
		}
	}
	return ""
}

func (w *writer) node(n *nethtml.Node) {
	switch n.Type {
	case nethtml.TextNode:
		w.b.WriteString(xmlText(n.Data, false))
		return
	case nethtml.ElementNode:
	default:
		w.children(n)
		return
	}
	tag := strings.ToLower(n.Data)
	switch {
	case dropTags[tag]:
		return
	case tag == "img":
		w.image(n)
		return
	case blockAsDiv[tag]:
		w.b.WriteString("<div>")
		w.children(n)
		w.b.WriteString("</div>")
		return
	case !keepTags[tag]:
		w.children(n) // span, font, picture...: their content only
		return
	}
	w.b.WriteString("<" + tag)
	switch tag {
	case "a":
		if h := attrOf(n, "href"); h != "" {
			if ref, err := w.base.Parse(h); err == nil && (ref.Scheme == "http" || ref.Scheme == "https") {
				w.b.WriteString(` href="` + xmlText(ref.String(), true) + `"`)
			}
		}
	case "td", "th":
		for _, k := range []string{"colspan", "rowspan"} {
			if v := attrOf(n, k); v != "" && strings.Trim(v, "0123456789") == "" {
				w.b.WriteString(" " + k + `="` + v + `"`)
			}
		}
	case "ol":
		if v := attrOf(n, "start"); v != "" && strings.Trim(v, "0123456789") == "" {
			w.b.WriteString(` start="` + v + `"`)
		}
	}
	if voidTags[tag] {
		w.b.WriteString("/>")
		return
	}
	w.b.WriteString(">")
	w.children(n)
	w.b.WriteString("</" + tag + ">")
}

func (w *writer) children(n *nethtml.Node) {
	for c := n.FirstChild; c != nil; c = c.NextSibling {
		w.node(c)
	}
}

// image puts a picture in the book (JPEG, PNG or GIF, which every Kobo shows), or leaves it out.
func (w *writer) image(n *nethtml.Node) {
	src := firstOf(attrOf(n, "src"), attrOf(n, "data-src"))
	if src == "" || strings.HasPrefix(src, "data:") {
		if set := attrOf(n, "srcset"); set != "" {
			src = strings.Fields(strings.Split(set, ",")[0] + " ")[0]
		}
	}
	ref, err := w.base.Parse(strings.TrimSpace(src))
	if src == "" || err != nil || (ref.Scheme != "http" && ref.Scheme != "https") {
		return
	}
	name, ok := w.seen[ref.String()]
	if !ok {
		name = w.fetchImage(ref.String())
		w.seen[ref.String()] = name
	}
	if name == "" {
		return
	}
	w.b.WriteString(`<img src="` + name + `" alt="` + xmlText(attrOf(n, "alt"), true) + `"/>`)
}

func (w *writer) fetchImage(address string) string {
	if len(w.images) >= maxImages || w.total >= maxImagesBytes {
		return ""
	}
	req, _ := http.NewRequest("GET", address, nil)
	req.Header.Set("User-Agent", articleAgent)
	req.Header.Set("Accept", "image/jpeg,image/png,image/gif;q=0.9,*/*;q=0.5")
	res, err := articleClient.Do(req)
	if err != nil {
		return ""
	}
	defer res.Body.Close()
	if res.StatusCode != http.StatusOK {
		return ""
	}
	data, err := io.ReadAll(io.LimitReader(res.Body, maxImageBytes+1))
	if err != nil || len(data) > maxImageBytes || w.total+len(data) > maxImagesBytes {
		return ""
	}
	ext := map[string]string{"image/jpeg": "jpg", "image/png": "png", "image/gif": "gif"}
	mime := http.DetectContentType(data)
	e, ok := ext[mime]
	if !ok {
		return ""
	}
	name := fmt.Sprintf("images/%d.%s", len(w.images)+1, e)
	w.images = append(w.images, epubImage{name: name, mime: mime, data: data})
	w.total += len(data)
	return name
}

// ------------------------------------------------------------------ the EPUB

func newUUID() string {
	b := make([]byte, 16)
	_, _ = rand.Read(b)
	b[6] = b[6]&0x0f | 0x40
	b[8] = b[8]&0x3f | 0x80
	return fmt.Sprintf("%x-%x-%x-%x-%x", b[0:4], b[4:6], b[6:8], b[8:10], b[10:16])
}

const articleCSS = `body { margin: 0 4%; line-height: 1.5; }
h1 { font-size: 1.6em; line-height: 1.2; margin: 1em 0 .4em; }
.meta { font-size: .85em; margin: 0 0 .3em; }
.source { font-size: .8em; margin: 0 0 1.6em; word-wrap: break-word; }
img { max-width: 100%; height: auto; }
figure { margin: 1em 0; }
figcaption { font-size: .85em; }
pre { white-space: pre-wrap; font-size: .85em; }
blockquote { margin: 1em 1.5em; font-style: italic; }
table { border-collapse: collapse; }
td, th { border: 1px solid #999; padding: .2em .4em; }
`

func buildEPUB(art readability.Article, title string, page *url.URL) ([]byte, error) {
	w := &writer{base: page, seen: map[string]string{}}
	w.children(art.Node)
	content := w.b.String()

	lang := strings.TrimSpace(art.Language)
	if lang == "" || len(lang) > 20 || strings.ContainsAny(lang, " <>\"&") {
		lang = "en"
	}
	site := strings.TrimSpace(art.SiteName)
	if site == "" {
		site = strings.TrimPrefix(page.Hostname(), "www.")
	}
	var meta []string
	if by := strings.TrimSpace(art.Byline); by != "" {
		meta = append(meta, by)
	}
	meta = append(meta, site)
	if art.PublishedTime != nil {
		meta = append(meta, art.PublishedTime.Format("2 January 2006"))
	}
	t := xmlText(title, true)
	id := "urn:uuid:" + newUUID()
	modified := time.Now().UTC().Format("2006-01-02T15:04:05Z")

	chapter := `<?xml version="1.0" encoding="utf-8"?>
<!DOCTYPE html>
<html xmlns="http://www.w3.org/1999/xhtml" xml:lang="` + lang + `" lang="` + lang + `">
<head><meta charset="utf-8"/><title>` + t + `</title><link rel="stylesheet" type="text/css" href="style.css"/></head>
<body>
<h1>` + t + `</h1>
<p class="meta">` + xmlText(strings.Join(meta, " · "), false) + `</p>
<p class="source"><a href="` + xmlText(page.String(), true) + `">` + xmlText(page.String(), false) + `</a></p>
` + content + `
</body>
</html>
`
	var manifest strings.Builder
	for i, im := range w.images {
		fmt.Fprintf(&manifest, "    <item id=\"img%d\" href=\"%s\" media-type=\"%s\"/>\n", i+1, im.name, im.mime)
	}
	creator := ""
	if by := strings.TrimSpace(art.Byline); by != "" {
		creator = "    <dc:creator>" + xmlText(by, false) + "</dc:creator>\n"
	}
	opf := `<?xml version="1.0" encoding="utf-8"?>
<package xmlns="http://www.idpf.org/2007/opf" version="3.0" unique-identifier="id" xml:lang="` + lang + `">
  <metadata xmlns:dc="http://purl.org/dc/elements/1.1/">
    <dc:identifier id="id">` + id + `</dc:identifier>
    <dc:title>` + t + `</dc:title>
    <dc:language>` + lang + `</dc:language>
` + creator + `    <dc:publisher>` + xmlText(site, false) + `</dc:publisher>
    <dc:source>` + xmlText(page.String(), false) + `</dc:source>
    <dc:description>` + xmlText(art.Excerpt, false) + `</dc:description>
    <meta property="dcterms:modified">` + modified + `</meta>
  </metadata>
  <manifest>
    <item id="nav" href="nav.xhtml" media-type="application/xhtml+xml" properties="nav"/>
    <item id="ncx" href="toc.ncx" media-type="application/x-dtbncx+xml"/>
    <item id="css" href="style.css" media-type="text/css"/>
    <item id="article" href="article.xhtml" media-type="application/xhtml+xml"/>
` + manifest.String() + `  </manifest>
  <spine toc="ncx">
    <itemref idref="article"/>
  </spine>
</package>
`
	nav := `<?xml version="1.0" encoding="utf-8"?>
<!DOCTYPE html>
<html xmlns="http://www.w3.org/1999/xhtml" xmlns:epub="http://www.idpf.org/2007/ops">
<head><meta charset="utf-8"/><title>` + t + `</title></head>
<body><nav epub:type="toc"><ol><li><a href="article.xhtml">` + t + `</a></li></ol></nav></body>
</html>
`
	ncx := `<?xml version="1.0" encoding="utf-8"?>
<ncx xmlns="http://www.daisy.org/z3986/2005/ncx/" version="2005-1">
  <head><meta name="dtb:uid" content="` + id + `"/></head>
  <docTitle><text>` + t + `</text></docTitle>
  <navMap><navPoint id="p1" playOrder="1"><navLabel><text>` + t + `</text></navLabel><content src="article.xhtml"/></navPoint></navMap>
</ncx>
`
	container := `<?xml version="1.0" encoding="utf-8"?>
<container version="1.0" xmlns="urn:oasis:names:tc:opendocument:xmlns:container">
  <rootfiles><rootfile full-path="OEBPS/content.opf" media-type="application/oebps-package+xml"/></rootfiles>
</container>
`
	var buf bytes.Buffer
	z := zip.NewWriter(&buf)
	// The mimetype comes first, stored (not compressed), as EPUB requires.
	mt, err := z.CreateHeader(&zip.FileHeader{Name: "mimetype", Method: zip.Store})
	if err != nil {
		return nil, err
	}
	_, _ = mt.Write([]byte("application/epub+zip"))
	files := []struct {
		name string
		data []byte
	}{
		{"META-INF/container.xml", []byte(container)},
		{"OEBPS/content.opf", []byte(opf)},
		{"OEBPS/nav.xhtml", []byte(nav)},
		{"OEBPS/toc.ncx", []byte(ncx)},
		{"OEBPS/style.css", []byte(articleCSS)},
		{"OEBPS/article.xhtml", []byte(chapter)},
	}
	for _, im := range w.images {
		files = append(files, struct {
			name string
			data []byte
		}{"OEBPS/" + im.name, im.data})
	}
	for _, f := range files {
		fw, err := z.Create(f.name)
		if err != nil {
			return nil, err
		}
		if _, err := fw.Write(f.data); err != nil {
			return nil, err
		}
	}
	if err := z.Close(); err != nil {
		return nil, err
	}
	return buf.Bytes(), nil
}

// for tests: "nickeldrop article <url> <out.epub>" makes the book without the relay.
func articleCommand(pageURL, out string) error {
	book, name, err := makeArticle(pageURL, "")
	if err != nil {
		return err
	}
	if out == "" {
		out = name
	}
	if err := os.WriteFile(out, book, 0o644); err != nil {
		return err
	}
	fmt.Printf("%s (%d bytes)\n", out, len(book))
	return nil
}
