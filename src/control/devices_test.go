package main

import (
	"context"
	"net"
	"os"
	"path/filepath"
	"strings"
	"testing"
)

func TestSwitchDevicesAndResolveChangedAddress(t *testing.T) {
	makeEndpoint := func() *endpoint {
		e, err := newEndpoint(t.TempDir())
		if err != nil {
			t.Fatal(err)
		}
		return e
	}
	a, b, v := makeEndpoint(), makeEndpoint(), makeEndpoint()
	for i, c := range []*endpoint{a, b} {
		ip := []string{"127.0.0.2", "127.0.0.3"}[i]
		if err := c.listen(net.JoinHostPort(ip, port)); err != nil {
			t.Fatal(err)
		}
		defer c.listener.Close()
	}
	connect := func(c *endpoint, pair bool) event {
		if !v.begin(nil, c.listener.Addr().String()) {
			t.Fatal("busy")
		}
		if pair {
			x, y := waitKind(t, c, "pair"), waitKind(t, v, "pair")
			c.approve(x.id, true)
			v.approve(y.id, true)
		}
		waitKind(t, c, "connected")
		return waitKind(t, v, "connected")
	}
	x := connect(a, true)
	keyA := strings.Fields(x.value)[1]
	if !v.editDevice(keyA, "Рабочий ноутбук", false) {
		t.Fatal("rename")
	}
	v.begin(nil, b.listener.Addr().String())
	bx, vx := waitKind(t, b, "pair"), waitKind(t, v, "pair")
	v.approve(vx.id, false)
	b.approve(bx.id, false)
	waitKind(t, b, "closed")
	waitKind(t, v, "closed")
	if !v.send(x.id, "stop 7") || waitKind(t, a, "message").value != "stop 7" {
		t.Fatal("candidate failure lost current session")
	}
	y := connect(b, true)
	keyB := strings.Fields(y.value)[1]
	waitKind(t, v, "closed")
	waitKind(t, a, "closed")
	v.mu.Lock()
	d := v.devices[keyA]
	d.IP = "127.0.0.3"
	v.updateDevice(keyA, &d)
	v.mu.Unlock()
	// First disconnect B so it can answer at the stale address and present the wrong key.
	v.closeSession(y.id)
	waitKind(t, b, "closed")
	waitKind(t, v, "closed")
	v.resolve = func(_ context.Context, key string) string {
		if key != keyA {
			t.Error(key)
		}
		return "127.0.0.2"
	}
	if v.beginFor(nil, "", keyA) == 0 {
		t.Fatal("select saved")
	}
	waitKind(t, a, "connected")
	z := waitKind(t, v, "connected")
	if strings.Fields(z.value)[1] != keyA {
		t.Fatal("wrong client")
	}
	if !v.editDevice(keyB, "", true) || !v.send(z.id, "stop 8") {
		t.Fatal("forget other disturbed connection")
	}
	v.closeSession(z.id)
	waitKind(t, v, "closed")
	restored, err := newEndpoint(v.dir)
	if err != nil {
		t.Fatal(err)
	}
	if err = restored.loadBook(); err != nil {
		t.Fatal(err)
	}
	if len(restored.devices) != 1 || restored.devices[keyA].Name != "Рабочий ноутбук" || restored.devices[keyA].IP != "127.0.0.2" {
		t.Fatal(restored.devices)
	}
}

func TestMigrateAndForgetLastKey(t *testing.T) {
	dir := t.TempDir()
	key := strings.Repeat("12", 32)
	if err := os.WriteFile(filepath.Join(dir, "paired.key"), []byte(key), 0600); err != nil {
		t.Fatal(err)
	}
	e, err := newEndpoint(dir)
	if err != nil {
		t.Fatal(err)
	}
	if err = e.loadBook(); err != nil {
		t.Fatal(err)
	}
	if e.devices[key].Key != key || !e.editDevice(key, "", true) {
		t.Fatal("legacy trust missing")
	}
	e.devices = nil
	if err = e.loadBook(); err != nil || len(e.devices) != 0 {
		t.Fatal("forgotten key reimported", err)
	}
}

func TestConfirmedAddressMovesWithIdentity(t *testing.T) {
	e, err := newEndpoint(t.TempDir())
	if err != nil {
		t.Fatal(err)
	}
	first, second := strings.Repeat("12", 32), strings.Repeat("34", 32)
	ip := "192.0.2.4"
	if err := e.remember(first, ip, "Первый", "02:00:00:00:00:01"); err != nil {
		t.Fatal(err)
	}
	if err := e.remember(second, ip, "Второй", "02:00:00:00:00:02"); err != nil {
		t.Fatal(err)
	}
	if d := e.devices[first]; d.Name != "Первый" || d.IP != "" || d.MAC != "" {
		t.Fatal(d)
	}
	if got := e.atIP(ip); got.Key != second {
		t.Fatal(got)
	}
}
