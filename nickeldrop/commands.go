// Commands the NickelDrop mod runs for its screen and dialogs. Each prints one line of JSON:
// {"ok": true, ...} or {"ok": false, "error": "..."}.
package main

import (
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"os"
	"strings"
	"time"
)

func printJSON(v any) {
	out, _ := json.Marshal(v)
	fmt.Println(string(out))
}

func printErr(err error) {
	printJSON(map[string]any{"ok": false, "error": err.Error()})
}

// device loads the e-reader's own account, claiming it if needed, after waiting for the network.
func device() (*deviceConf, error) {
	d, err := loadDevice()
	if err == errNoDevice {
		return nil, errors.New("NickelDrop isn't set up on this Kobo yet. Set it up from the web installer.")
	}
	return d, err
}

func command(cmd string, args []string) bool {
	arg := func(i int) string {
		if i < len(args) {
			return args[i]
		}
		return ""
	}
	switch cmd {
	case "code": // a connect code for a new browser or app
		d, err := device()
		if err != nil {
			printErr(err)
			return true
		}
		var out struct {
			Code    string `json:"code"`
			Expires int64  `json:"expires"`
		}
		if err := d.callJSON("POST", "/code", map[string]any{}, &out); err != nil {
			printErr(err)
			return true
		}
		_ = os.WriteFile(fastPath(), nil, 0o644) // only its time counts (the code itself isn't kept)
		_ = os.Chtimes(fastPath(), time.Now(), time.Now())
		printJSON(map[string]any{"ok": true, "code": out.Code, "expires": out.Expires,
			"seconds": int(time.Until(time.UnixMilli(out.Expires)).Seconds())})
	case "cancel-code":
		d, err := device()
		if err == nil {
			err = d.callJSON("DELETE", "/code", nil, nil)
		}
		if err != nil {
			printErr(err)
			return true
		}
		_ = os.Remove(fastPath())
		printJSON(map[string]any{"ok": true})
	case "manage": // everything the NickelDrop screen shows
		d, err := device()
		if err != nil {
			printErr(err)
			return true
		}
		active, pending, err := d.sessions()
		if err != nil {
			printErr(err)
			return true
		}
		type file struct {
			Name string `json:"name"`
			Size int64  `json:"size"`
			From string `json:"from,omitempty"`
			Left string `json:"left,omitempty"`
		}
		links, files := []pollLink{}, []file{}
		if items, err := d.list(); err == nil {
			for _, it := range items {
				if it.Kind == "link" {
					links = append(links, pollLink{ID: it.ref(), Title: it.Title, URL: it.URL, From: it.From, Left: it.left()})
				} else {
					files = append(files, file{Name: it.Name, Size: it.Size, From: it.From, Left: it.left()})
				}
			}
		}
		downloading, percent, working := "", 0, workerRunning()
		if working {
			st := readStatus()
			downloading = st.Current
			if st.Size > 0 {
				percent = int(st.Got * 100 / st.Size)
			}
		}
		printJSON(map[string]any{"ok": true, "device_id": d.DeviceID, "relay": d.Relay,
			"sessions": active, "requests": pending, "links": links, "files": files,
			"files_waiting": len(files), "downloading": downloading, "percent": percent, "working": working})
	case "approve": // approve <session> yes|no
		sid, answer := arg(0), arg(1)
		if !sessionIDRe.MatchString(sid) || (answer != "yes" && answer != "no") {
			printErr(errors.New("usage: approve <session> yes|no"))
			return true
		}
		d, err := device()
		if err != nil {
			printErr(err)
			return true
		}
		var out struct {
			State string `json:"state"`
		}
		if err := d.callJSON("POST", "/sessions/"+sid+"/approve", map[string]any{"allow": answer == "yes"}, &out); err != nil {
			printErr(err)
			return true
		}
		if answer == "yes" { // a code works once: there's nothing more to wait for
			_ = os.Remove(fastPath())
		}
		printJSON(map[string]any{"ok": true, "state": out.State})
	case "download": // the "Download" button: collect the waiting books now, not at the next check
		running := workerRunning()
		if !running {
			startWorker()
		}
		printJSON(map[string]any{"ok": true, "already": running})
	case "remove": // remove <session>
		sid := arg(0)
		if !sessionIDRe.MatchString(sid) {
			printErr(errors.New("usage: remove <session>"))
			return true
		}
		d, err := device()
		if err == nil {
			err = d.callJSON("DELETE", "/sessions/"+sid, nil, nil)
		}
		if err != nil {
			printErr(err)
			return true
		}
		printJSON(map[string]any{"ok": true})
	case "open-link", "drop-link": // <ref>: takes the link off the relay; open-link prints where it goes
		id := json.Number(strings.TrimPrefix(arg(0), "d:"))
		if _, err := id.Int64(); err != nil {
			printErr(errors.New("bad link"))
			return true
		}
		d, err := device()
		if err != nil {
			printErr(err)
			return true
		}
		res, err := d.take(id, cmd == "drop-link")
		if err != nil {
			printErr(err)
			return true
		}
		defer res.Body.Close()
		var out struct {
			URL string `json:"url"`
		}
		_ = json.NewDecoder(io.LimitReader(res.Body, 64<<10)).Decode(&out)
		printJSON(map[string]any{"ok": true, "url": out.URL})
	default:
		return false
	}
	return true
}
