// The e-reader's own account on the relay (docs/nickeldrop-design.md): NickelDrop set up from the
// web installer, with the Kobo as the owner.
//
//	.adds/nickeldrop/setup.json   {"relay", "device_id", "setup_token"} written by the installer
//	.adds/nickeldrop/device.json  this e-reader's id and private keys (made here, never sent)
//
// On the first poll after the installer, nickeldrop makes its keys, claims the device with the
// one-time setup token, and deletes setup.json. From then on every request is signed.
package main

import (
	"bytes"
	"crypto/ecdh"
	"crypto/ed25519"
	"crypto/rand"
	"crypto/sha256"
	"encoding/base64"
	"encoding/hex"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"net/http"
	"net/url"
	"os"
	"path/filepath"
	"regexp"
	"strconv"
	"strings"
	"time"
)

type deviceConf struct {
	Relay    string `json:"relay"`
	DeviceID string `json:"device_id"`
	SignKey  string `json:"sign_key"` // Ed25519 seed, base64url
	EncKey   string `json:"enc_key"`  // X25519 private key, base64url (for end-to-end encryption later)
	Claimed  bool   `json:"claimed"`
}

type setupFile struct {
	Relay      string `json:"relay"`
	DeviceID   string `json:"device_id"`
	SetupToken string `json:"setup_token"`
}

var (
	deviceIDRe  = regexp.MustCompile(`^[0-9a-f]{32}$`)
	sessionIDRe = regexp.MustCompile(`^[0-9a-f]{32}$`)
	b64         = base64.RawURLEncoding
)

func devicePath() string { return filepath.Join(home, "device.json") }
func setupPath() string  { return filepath.Join(home, "setup.json") }

// errNoDevice: this Kobo wasn't set up from the web installer.
var errNoDevice = errors.New("not set up from the web installer")

// loadDevice returns the claimed device, claiming it first if the installer left a setup file.
func loadDevice() (*deviceConf, error) {
	var setup setupFile
	if data, err := os.ReadFile(setupPath()); err == nil {
		if json.Unmarshal(data, &setup) != nil || !deviceIDRe.MatchString(setup.DeviceID) || setup.SetupToken == "" || !goodRelay(setup.Relay) {
			return nil, errors.New("the file .adds/nickeldrop/setup.json from the installer is damaged. Run the installer again.")
		}
		setup.Relay = strings.TrimRight(setup.Relay, "/")
		return claim(setup)
	}
	data, err := os.ReadFile(devicePath())
	if err != nil {
		return nil, errNoDevice
	}
	var d deviceConf
	if json.Unmarshal(data, &d) != nil || !deviceIDRe.MatchString(d.DeviceID) || !goodRelay(d.Relay) || d.signer() == nil {
		return nil, errors.New("the file .adds/nickeldrop/device.json is damaged. Set NickelDrop up again from the web installer.")
	}
	if !d.Claimed {
		return nil, errors.New("this Kobo's setup didn't finish. Run the web installer again.")
	}
	return &d, nil
}

func goodRelay(s string) bool {
	u, err := url.Parse(s)
	return err == nil && (u.Scheme == "https" || (u.Scheme == "http" && isLocal(u.Hostname()))) && u.Host != "" &&
		(u.Path == "" || u.Path == "/") && u.RawQuery == ""
}

func isLocal(host string) bool {
	return host == "localhost" || host == "127.0.0.1" || host == "::1" || strings.HasPrefix(host, "192.168.") || strings.HasPrefix(host, "10.")
}

func claim(setup setupFile) (*deviceConf, error) {
	// Keys made on an earlier try (when the answer got lost) are used again, so a claim that went
	// through can be recognised.
	var d deviceConf
	if data, err := os.ReadFile(devicePath()); err == nil {
		_ = json.Unmarshal(data, &d)
	}
	if d.DeviceID != setup.DeviceID || d.Relay != setup.Relay || d.signer() == nil || d.EncKey == "" {
		seed := make([]byte, ed25519.SeedSize)
		if _, err := rand.Read(seed); err != nil {
			return nil, err
		}
		enc, err := ecdh.X25519().GenerateKey(rand.Reader)
		if err != nil {
			return nil, err
		}
		d = deviceConf{Relay: setup.Relay, DeviceID: setup.DeviceID, SignKey: b64.EncodeToString(seed), EncKey: b64.EncodeToString(enc.Bytes())}
	}
	d.Claimed = false
	if err := writeJSON(devicePath(), d); err != nil {
		return nil, fmt.Errorf("couldn't save this Kobo's keys: %v", err)
	}
	encPriv, err := ecdh.X25519().NewPrivateKey(mustB64(d.EncKey))
	if err != nil {
		return nil, err
	}
	body, _ := json.Marshal(map[string]string{
		"setup_token": setup.SetupToken,
		"sign_pub":    b64.EncodeToString(d.signer().Public().(ed25519.PublicKey)),
		"enc_pub":     b64.EncodeToString(encPriv.PublicKey().Bytes()),
	})
	waitForNetwork(d.Relay, time.Now().Add(3*time.Second))
	req, _ := http.NewRequest("POST", d.Relay+"/d/"+d.DeviceID+"/claim", bytes.NewReader(body))
	req.Header.Set("Content-Type", "application/json")
	req.Header.Set("User-Agent", userAgent)
	res, err := (&http.Client{Timeout: 20 * time.Second}).Do(req)
	if err != nil {
		return nil, explain(err)
	}
	defer res.Body.Close()
	var answer struct {
		Error   string `json:"error"`
		Claimed bool   `json:"claimed"`
	}
	_ = json.NewDecoder(io.LimitReader(res.Body, 64<<10)).Decode(&answer)
	switch {
	case res.StatusCode == 200:
	case res.StatusCode == 409 && answer.Claimed:
		// Already claimed: by this Kobo on an earlier try (its keys work), or by someone else.
		d.Claimed = true
		if _, err := d.call("GET", "/sessions", nil, 15*time.Second); err != nil {
			d.Claimed = false
			_ = os.Remove(setupPath())
			return nil, errors.New("this setup was already used by another e-reader. Run the web installer again for this Kobo.")
		}
	case res.StatusCode == 401:
		_ = os.Remove(setupPath())
		return nil, errors.New("the relay didn't accept this Kobo's setup. Run the web installer again.")
	case res.StatusCode == 404:
		_ = os.Remove(setupPath())
		return nil, errors.New("the relay doesn't know this e-reader (unused setups are removed after 30 days). Run the web installer again.")
	case answer.Error != "":
		return nil, errors.New(answer.Error)
	default:
		return nil, fmt.Errorf("the relay answered %d", res.StatusCode)
	}
	d.Claimed = true
	if err := writeJSON(devicePath(), d); err != nil {
		return nil, fmt.Errorf("couldn't save this Kobo's keys: %v", err)
	}
	_ = os.Remove(setupPath())
	return &d, nil
}

func mustB64(s string) []byte {
	b, _ := b64.DecodeString(s)
	return b
}

func (d *deviceConf) signer() ed25519.PrivateKey {
	seed := mustB64(d.SignKey)
	if len(seed) != ed25519.SeedSize {
		return nil
	}
	return ed25519.NewKeyFromSeed(seed)
}

// call sends a signed request to /d/<id><path> and returns the answer (200 only).
func (d *deviceConf) call(method, path string, body []byte, timeout time.Duration) (*http.Response, error) {
	full := d.Relay + "/d/" + d.DeviceID + path
	u, err := url.Parse(full)
	if err != nil {
		return nil, err
	}
	if body == nil {
		body = []byte{}
	}
	nonce := make([]byte, 18)
	_, _ = rand.Read(nonce)
	secs := strconv.FormatInt(time.Now().Unix(), 10)
	sum := sha256.Sum256(body)
	target := u.EscapedPath()
	if u.RawQuery != "" {
		target += "?" + u.RawQuery
	}
	msg := "ND1\n" + method + "\n" + target + "\n" + secs + "\n" + b64.EncodeToString(nonce) + "\n" + hex.EncodeToString(sum[:])
	sig := ed25519.Sign(d.signer(), []byte(msg))

	var rd io.Reader
	if len(body) > 0 || method == "POST" {
		rd = bytes.NewReader(body)
	}
	req, err := http.NewRequest(method, full, rd)
	if err != nil {
		return nil, err
	}
	req.Header.Set("Authorization", "ND1 device."+secs+"."+b64.EncodeToString(nonce)+"."+b64.EncodeToString(sig))
	if len(body) > 0 {
		req.Header.Set("Content-Type", "application/json")
	}
	req.Header.Set("User-Agent", userAgent)
	cl := client
	if timeout > 0 {
		cl = &http.Client{Timeout: timeout}
	}
	res, err := cl.Do(req)
	if err != nil {
		return nil, explain(err)
	}
	if res.StatusCode == 200 {
		return res, nil
	}
	defer res.Body.Close()
	var e struct {
		Error string `json:"error"`
		Clock bool   `json:"clock"`
	}
	_ = json.NewDecoder(io.LimitReader(res.Body, 64<<10)).Decode(&e)
	switch {
	case e.Clock:
		return nil, errors.New("the Kobo's clock is off by more than five minutes. Set the date and time in its settings.")
	case res.StatusCode == 401:
		return nil, errors.New("the relay doesn't know this Kobo's key anymore (was it recovered or set up again?). Run the web installer again.")
	case res.StatusCode == 404 && e.Error == "There's no e-reader with that id.":
		return nil, errors.New("the relay doesn't know this e-reader anymore. Run the web installer again.")
	case e.Error != "":
		return nil, errors.New(e.Error)
	}
	return nil, fmt.Errorf("the relay answered %d", res.StatusCode)
}

func (d *deviceConf) callJSON(method, path string, in any, out any) error {
	var body []byte
	if in != nil {
		body, _ = json.Marshal(in)
	}
	res, err := d.call(method, path, body, 20*time.Second)
	if err != nil {
		return err
	}
	defer res.Body.Close()
	if out == nil {
		return nil
	}
	if err := json.NewDecoder(io.LimitReader(res.Body, 1<<20)).Decode(out); err != nil {
		return errors.New("the relay sent an unexpected answer")
	}
	return nil
}

// ------------------------------------------------------------------ sessions and codes

type session struct {
	ID       string `json:"id"`
	Name     string `json:"name"`
	Kind     string `json:"kind"`
	State    string `json:"state"`
	Created  int64  `json:"created"`
	Approved int64  `json:"approved,omitempty"`
	LastUsed int64  `json:"last_used,omitempty"`
	Country  string `json:"country,omitempty"`
}

func (d *deviceConf) sessions() (active, pending []session, err error) {
	var out struct {
		Sessions []session `json:"sessions"`
	}
	if err := d.callJSON("GET", "/sessions", nil, &out); err != nil {
		return nil, nil, err
	}
	active, pending = []session{}, []session{}
	for _, s := range out.Sessions {
		if s.State == "pending" {
			if time.Since(time.UnixMilli(s.Created)) < 10*time.Minute {
				pending = append(pending, s)
			}
		} else {
			active = append(active, s)
		}
	}
	return active, pending, nil
}

// A code was made lately: the mod looks more often, and poll asks for connect requests.
func fastPath() string { return filepath.Join(state, "code_made") }

func codeAge() time.Duration {
	info, err := os.Stat(fastPath())
	if err != nil {
		return 24 * time.Hour
	}
	return time.Since(info.ModTime())
}

// ------------------------------------------------------------------ the inbox

func (d *deviceConf) list() ([]item, error) {
	var out struct {
		Items []item `json:"items"`
	}
	// Which model, and which versions, so the senders can say when the Kobo needs an update.
	report := map[string]any{"model": modelName(), "version": version, "addon": addonVersion()}
	if err := d.callJSON("POST", "/inbox/list", report, &out); err != nil {
		return nil, err
	}
	return out.Items, nil
}

func (d *deviceConf) take(id json.Number, discard bool) (*http.Response, error) {
	body, _ := json.Marshal(map[string]any{"id": id, "discard": discard})
	return d.call("POST", "/inbox/take", body, downloadTimeout)
}
