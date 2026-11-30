package main

import (
	"net"
	"os"
	"path/filepath"
	"strings"
	"testing"
	"time"
)

func waitKind(t *testing.T, e *endpoint, kind string) event {
	t.Helper()
	select {
	case v := <-e.events:
		if v.kind != kind {
			t.Fatalf("wanted %s, got %+v", kind, v)
		}
		return v
	case <-time.After(4 * time.Second):
		t.Fatal("timed out waiting for " + kind)
	}
	panic("unreachable")
}
func TestPairReconnectAndRejectUnknownKey(t *testing.T) {
	mk := func(dir string) *endpoint {
		e, err := newEndpoint(dir)
		if err != nil {
			t.Fatal(err)
		}
		return e
	}
	dir := t.TempDir()
	client := mk(filepath.Join(dir, "client"))
	viewer := mk(filepath.Join(dir, "viewer"))
	if err := client.listen("127.0.0.1:0"); err != nil {
		t.Fatal(err)
	}
	defer client.listener.Close()
	address := client.listener.Addr().String()
	for attempt := 0; attempt < 3; attempt++ {
		if attempt == 2 {
			if err := client.forget(); err != nil {
				t.Fatal(err)
			}
		}
		if !viewer.begin(nil, address) {
			t.Fatal("busy")
		}
		if attempt != 1 {
			a, b := waitKind(t, client, "pair"), waitKind(t, viewer, "pair")
			if a.value != b.value {
				t.Fatal("pairing codes differ")
			}
			client.approve(a.id, true)
			viewer.approve(b.id, true)
		}
		a := waitKind(t, client, "connected")
		b := waitKind(t, viewer, "connected")
		if !viewer.send(b.id, "start") {
			t.Fatal("send failed")
		}
		if got := waitKind(t, client, "message"); got.value != "start" {
			t.Fatal(got)
		}
		client.closeSession(a.id)
		waitKind(t, client, "closed")
		waitKind(t, viewer, "closed")
		viewer = mk(filepath.Join(dir, "viewer"))
	}
	stranger := mk(filepath.Join(dir, "stranger"))
	addr, _, _ := net.SplitHostPort(address)
	if addr != "127.0.0.1" {
		t.Fatal(addr)
	}
	stranger.begin(nil, address)
	if got := waitKind(t, client, "closed"); !strings.Contains(got.value, "unknown peer") {
		t.Fatal(got)
	}
	stranger.closeSession(0)
	if _, err := os.Stat(filepath.Join(stranger.dir, "paired.key")); !os.IsNotExist(err) {
		t.Fatal("unexpected pin")
	}
}
