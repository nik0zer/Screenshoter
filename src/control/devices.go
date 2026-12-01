package main

import (
	"encoding/hex"
	"encoding/json"
	"errors"
	"net"
	"os"
	"path/filepath"
	"sort"
	"strings"
	"time"
	"unicode"
	"unicode/utf8"
)

type device struct {
	Key  string `json:"key"`
	Name string `json:"name"`
	IP   string `json:"last_ip,omitempty"`
	MAC  string `json:"last_mac,omitempty"`
	Seen int64  `json:"last_seen,omitempty"`
}

func validKey(key string) bool {
	b, err := hex.DecodeString(key)
	return err == nil && len(b) == 32 && key == strings.ToLower(key)
}
func validName(s string) bool {
	return s != "" && utf8.ValidString(s) && utf8.RuneCountInString(s) <= 64 && strings.IndexFunc(s, func(r rune) bool {
		return unicode.IsControl(r) || unicode.Is(unicode.Cf, r) || r == '\u2028' || r == '\u2029'
	}) < 0
}
func deviceName(key, name string) string {
	name = strings.TrimSpace(name)
	if validName(name) && name != "Screenshoter Projection" {
		return name
	}
	return "Устройство " + key[:8]
}

// All book operations run under endpoint.mu. The JSON file is authoritative after migration.
func (e *endpoint) loadBook() error {
	if e.devices != nil {
		return nil
	}
	path := filepath.Join(e.dir, "devices.json")
	data, err := os.ReadFile(path)
	book := map[string]device{}
	if err == nil {
		var rows []device
		if err = json.Unmarshal(data, &rows); err != nil {
			return err
		}
		for _, d := range rows {
			if !validKey(d.Key) || !validName(d.Name) || (d.IP != "" && net.ParseIP(d.IP).To4() == nil) {
				return errors.New("invalid device book")
			}
			book[d.Key] = d
		}
	} else if errors.Is(err, os.ErrNotExist) {
		legacy := filepath.Join(e.dir, "paired.key")
		pin, readErr := os.ReadFile(legacy)
		if readErr == nil {
			key := string(pin)
			if !validKey(key) {
				return errors.New("invalid saved key")
			}
			book[key] = device{Key: key, Name: deviceName(key, "")}
			if err = e.writeBook(book); err != nil {
				return err
			}
			if err = os.Remove(legacy); err != nil {
				return err
			}
		} else if !errors.Is(readErr, os.ErrNotExist) {
			return readErr
		}
	} else {
		return err
	}
	e.devices = book
	return nil
}
func sortedDevices(book map[string]device) []device {
	rows := make([]device, 0, len(book))
	for _, d := range book {
		rows = append(rows, d)
	}
	sort.Slice(rows, func(i, j int) bool {
		a, b := strings.ToLower(rows[i].Name), strings.ToLower(rows[j].Name)
		if a == b {
			return rows[i].Key < rows[j].Key
		}
		return a < b
	})
	return rows
}
func (e *endpoint) writeBook(book map[string]device) error {
	data, err := json.MarshalIndent(sortedDevices(book), "", "  ")
	if err != nil {
		return err
	}
	return atomicWrite(filepath.Join(e.dir, "devices.json"), data)
}
func (e *endpoint) updateDevice(key string, d *device) error {
	book := make(map[string]device, len(e.devices)+1)
	for k, v := range e.devices {
		if d != nil && d.IP != "" && v.IP == d.IP && k != key {
			v.IP, v.MAC = "", ""
		}
		book[k] = v
	}
	if d == nil {
		delete(book, key)
	} else {
		book[key] = *d
	}
	if err := e.writeBook(book); err != nil {
		return err
	}
	e.devices = book
	return nil
}
func (e *endpoint) remember(key, ip, name, mac string) error {
	d, ok := e.devices[key]
	if !ok {
		d = device{Key: key, Name: deviceName(key, name)}
	}
	d.IP, d.MAC, d.Seen = ip, mac, time.Now().UnixNano()
	return e.updateDevice(key, &d)
}
func (e *endpoint) atIP(ip string) device {
	var latest device
	for _, d := range e.devices {
		if d.IP == ip && (latest.Key == "" || d.Seen > latest.Seen) {
			latest = d
		}
	}
	return latest
}
func (e *endpoint) editDevice(key, name string, remove bool) bool {
	e.mu.Lock()
	defer e.mu.Unlock()
	d, ok := e.devices[key]
	if !ok {
		return false
	}
	if remove {
		if e.updateDevice(key, nil) != nil {
			return false
		}
		if s := e.active; s != nil && s.peer == key {
			s.stop()
		}
		if s := e.pending; s != nil && (s.expected == key || s.peer == key || s.peer == "") {
			s.stop()
		}
		return true
	}
	name = strings.TrimSpace(name)
	if !validName(name) {
		return false
	}
	d.Name = name
	return e.updateDevice(key, &d) == nil
}
