package main

import (
	"os"
	"path/filepath"
	"strings"
)

// Kobo product ids, the last three digits of the last field of .kobo/version
// (from pgaskin/koboutils). The site's installer has the same list.
var koboModels = map[string]string{
	"310": "Kobo Touch", "320": "Kobo Touch", "330": "Kobo Glo", "340": "Kobo Mini",
	"350": "Kobo Aura HD", "360": "Kobo Aura", "370": "Kobo Aura H2O", "371": "Kobo Glo HD",
	"372": "Kobo Touch 2.0", "373": "Kobo Aura ONE", "374": "Kobo Aura H2O", "375": "Kobo Aura",
	"376": "Kobo Clara HD", "377": "Kobo Forma", "378": "Kobo Aura H2O", "379": "Kobo Aura",
	"380": "Kobo Forma", "381": "Kobo Aura ONE", "382": "Kobo Nia", "383": "Kobo Sage",
	"384": "Kobo Libra H2O", "386": "Kobo Clara 2E", "387": "Kobo Elipsa", "388": "Kobo Libra 2",
	"389": "Kobo Elipsa 2E", "390": "Kobo Libra Colour", "391": "Kobo Clara BW", "393": "Kobo Clara Colour",
}

// modelName is this e-reader's model ("Kobo Clara Colour"), or "" when it isn't known.
func modelName() string {
	b, err := os.ReadFile(filepath.Join(onboard, ".kobo", "version"))
	if err != nil {
		return ""
	}
	fields := strings.Split(strings.TrimSpace(string(b)), ",")
	id := fields[len(fields)-1]
	if len(id) < 3 {
		return ""
	}
	return koboModels[id[len(id)-3:]]
}

// addonVersion is the add-on's version, from the mod-installed file it writes ("0.4.2 6.0.24004"),
// or "" when it isn't installed.
func addonVersion() string {
	b, err := os.ReadFile(filepath.Join(home, "mod-installed"))
	if err != nil {
		return ""
	}
	fields := strings.Fields(string(b))
	if len(fields) == 0 {
		return ""
	}
	return fields[0]
}
