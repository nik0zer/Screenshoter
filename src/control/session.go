package main

import (
	"context"
	"crypto/ecdsa"
	"crypto/elliptic"
	"crypto/rand"
	"crypto/sha256"
	"crypto/tls"
	"crypto/x509"
	"crypto/x509/pkix"
	"encoding/binary"
	"encoding/hex"
	"errors"
	"fmt"
	"io"
	"math/big"
	"net"
	"os"
	"path/filepath"
	"strings"
	"sync"
	"time"
)

const maxFrame = 64 * 1024

type event struct {
	id          int
	kind, value string
}
type session struct {
	id       int
	cancel   context.CancelFunc
	conn     net.Conn
	approved chan bool
	out      chan string
	ready    bool
}
type endpoint struct {
	mu       sync.Mutex
	active   *session
	next     int
	dir      string
	cert     tls.Certificate
	listener net.Listener
	events   chan event
}

func atomicWrite(path string, data []byte) error {
	f, err := os.CreateTemp(filepath.Dir(path), ".new-*")
	if err != nil {
		return err
	}
	defer os.Remove(f.Name())
	_, writeErr := f.Write(data)
	closeErr := f.Close()
	if writeErr != nil {
		return writeErr
	}
	if closeErr != nil {
		return closeErr
	}
	return os.Rename(f.Name(), path)
}

func newEndpoint(dir string) (*endpoint, error) {
	if err := os.MkdirAll(dir, 0700); err != nil {
		return nil, err
	}
	path := filepath.Join(dir, "identity.key")
	der, err := os.ReadFile(path)
	if errors.Is(err, os.ErrNotExist) {
		key, err := ecdsa.GenerateKey(elliptic.P256(), rand.Reader)
		if err != nil {
			return nil, err
		}
		der, err = x509.MarshalECPrivateKey(key)
		if err != nil {
			return nil, err
		}
		if err = atomicWrite(path, der); err != nil {
			return nil, err
		}
	} else if err != nil {
		return nil, err
	}
	key, err := x509.ParseECPrivateKey(der)
	if err != nil {
		return nil, err
	}
	tmpl := x509.Certificate{SerialNumber: big.NewInt(1), Subject: pkix.Name{CommonName: "Screenshoter Projection"},
		NotBefore: time.Now().Add(-time.Hour), NotAfter: time.Now().AddDate(2, 0, 0), KeyUsage: x509.KeyUsageDigitalSignature}
	cert, err := x509.CreateCertificate(rand.Reader, &tmpl, &tmpl, &key.PublicKey, key)
	if err != nil {
		return nil, err
	}
	return &endpoint{dir: dir, cert: tls.Certificate{Certificate: [][]byte{cert}, PrivateKey: key}, events: make(chan event, 64)}, nil
}
func (e *endpoint) listen(address string) error {
	l, err := net.Listen("tcp4", address)
	if err != nil {
		return err
	}
	e.listener = l
	go func() {
		for {
			c, err := l.Accept()
			if err != nil {
				return
			}
			if !e.begin(c, "") {
				c.Close()
			}
		}
	}()
	return nil
}
func (e *endpoint) begin(conn net.Conn, address string) bool {
	e.mu.Lock()
	defer e.mu.Unlock()
	if e.active != nil {
		return false
	}
	ctx, cancel := context.WithCancel(context.Background())
	e.next++
	s := &session{id: e.next, cancel: cancel, conn: conn, approved: make(chan bool, 1), out: make(chan string, 256)}
	e.active = s
	go func() {
		err := e.serve(ctx, s, conn, address)
		e.mu.Lock()
		cancel()
		if s.conn != nil {
			s.conn.Close()
		}
		if e.active == s {
			e.active = nil
		}
		e.mu.Unlock()
		detail := ""
		if err != nil {
			detail = err.Error()
		}
		e.events <- event{s.id, "closed", detail}
	}()
	return true
}
func (e *endpoint) serve(ctx context.Context, s *session, raw net.Conn, address string) error {
	server := raw != nil
	if !server {
		dialer := net.Dialer{Timeout: 6 * time.Second}
		var err error
		raw, err = dialer.DialContext(ctx, "tcp4", address)
		if err != nil {
			return err
		}
		e.mu.Lock()
		s.conn = raw
		e.mu.Unlock()
	}
	defer raw.Close()
	if ctx.Err() != nil {
		return ctx.Err()
	}
	raw.SetDeadline(time.Now().Add(12 * time.Second))
	config := &tls.Config{MinVersion: tls.VersionTLS13, Certificates: []tls.Certificate{e.cert}, NextProtos: []string{"screenshoter/1"}}
	var conn *tls.Conn
	if server {
		config.ClientAuth = tls.RequireAnyClientCert
		conn = tls.Server(raw, config)
	} else {
		// Both endpoints verify the public key below, before exchanging commands.
		config.InsecureSkipVerify = true
		conn = tls.Client(raw, config)
	}
	if err := conn.HandshakeContext(ctx); err != nil {
		return err
	}
	state := conn.ConnectionState()
	if len(state.PeerCertificates) != 1 || state.NegotiatedProtocol != "screenshoter/1" {
		return errors.New("incompatible peer")
	}
	keyHash := sha256.Sum256(state.PeerCertificates[0].RawSubjectPublicKeyInfo)
	key := hex.EncodeToString(keyHash[:])
	path := filepath.Join(e.dir, "paired.key")
	pin, err := os.ReadFile(path)
	fresh := errors.Is(err, os.ErrNotExist)
	if (!fresh && err != nil) || (!fresh && string(pin) != key) {
		return errors.New("unknown peer key")
	}
	// If either side forgot the pairing, both people need to see the new code.
	var flags [1]byte
	if fresh {
		flags[0] = 1
	}
	if _, err = conn.Write(flags[:]); err != nil {
		return err
	}
	if _, err = io.ReadFull(conn, flags[:]); err != nil {
		return err
	}
	if flags[0] > 1 {
		return errors.New("invalid pairing state")
	}
	raw.SetDeadline(time.Now().Add(65 * time.Second))
	if fresh || flags[0] == 1 {
		code, err := state.ExportKeyingMaterial("Screenshoter pairing code", nil, 4)
		if err != nil {
			return err
		}
		host, _, _ := net.SplitHostPort(raw.RemoteAddr().String())
		e.events <- event{s.id, "pair", fmt.Sprintf("%s  ·  %06d", host, binary.BigEndian.Uint32(code)%1000000)}
		select {
		case ok := <-s.approved:
			if !ok {
				return errors.New("pairing declined")
			}
		case <-ctx.Done():
			return ctx.Err()
		case <-time.After(60 * time.Second):
			return errors.New("pairing timed out")
		}
	}
	if _, err = conn.Write([]byte{1}); err != nil {
		return err
	}
	var accepted [1]byte
	if _, err = io.ReadFull(conn, accepted[:]); err != nil || accepted[0] != 1 {
		return errors.New("peer did not confirm pairing")
	}
	e.mu.Lock()
	if ctx.Err() != nil {
		e.mu.Unlock()
		return ctx.Err()
	}
	if fresh {
		err = atomicWrite(path, []byte(key))
	}
	if err == nil {
		s.ready = true
	}
	e.mu.Unlock()
	if err != nil {
		return err
	}
	host, _, _ := net.SplitHostPort(raw.RemoteAddr().String())
	e.events <- event{s.id, "connected", host}
	go func() {
		ticker := time.NewTicker(3 * time.Second)
		defer ticker.Stop()
		for {
			var message string
			select {
			case <-ctx.Done():
				return
			case message = <-s.out:
			case <-ticker.C:
				message = "ping"
			}
			conn.SetWriteDeadline(time.Now().Add(5 * time.Second))
			if err := writeFrame(conn, message); err != nil {
				raw.Close()
				return
			}
		}
	}()
	for {
		conn.SetReadDeadline(time.Now().Add(12 * time.Second))
		msg, err := readFrame(conn)
		if err != nil {
			return err
		}
		switch strings.SplitN(msg, " ", 2)[0] {
		case "ping":
			continue
		case "start", "stop", "offer", "answer", "state", "error", "ice":
			select {
			case e.events <- event{s.id, "message", msg}:
			default:
				return errors.New("control queue full")
			}
		default:
			return errors.New("unrecognized control message")
		}
	}
}
func writeFrame(w io.Writer, s string) error {
	if len(s) == 0 || len(s) > maxFrame {
		return errors.New("invalid frame size")
	}
	frame := make([]byte, 4+len(s))
	binary.BigEndian.PutUint32(frame, uint32(len(s)))
	copy(frame[4:], s)
	_, err := w.Write(frame)
	return err
}
func readFrame(r io.Reader) (string, error) {
	var header [4]byte
	if _, err := io.ReadFull(r, header[:]); err != nil {
		return "", err
	}
	n := binary.BigEndian.Uint32(header[:])
	if n == 0 || n > maxFrame {
		return "", errors.New("invalid frame size")
	}
	data := make([]byte, n)
	_, err := io.ReadFull(r, data)
	return string(data), err
}
func (s *session) stop() {
	s.cancel()
	if s.conn != nil {
		s.conn.Close()
	}
}
func (e *endpoint) forget() error {
	e.mu.Lock()
	defer e.mu.Unlock()
	if e.active != nil {
		e.active.stop()
	}
	err := os.Remove(filepath.Join(e.dir, "paired.key"))
	if errors.Is(err, os.ErrNotExist) {
		return nil
	}
	return err
}
func (e *endpoint) closeSession(id int) {
	e.mu.Lock()
	defer e.mu.Unlock()
	if s := e.active; s != nil && (id == 0 || id == s.id) {
		s.stop()
	}
}
func (e *endpoint) approve(id int, yes bool) {
	e.mu.Lock()
	defer e.mu.Unlock()
	if s := e.active; s != nil && s.id == id {
		select {
		case s.approved <- yes:
		default:
		}
	}
}
func (e *endpoint) send(id int, value string) bool {
	e.mu.Lock()
	defer e.mu.Unlock()
	if s := e.active; s != nil && s.id == id && s.ready {
		select {
		case s.out <- value:
			return true
		default:
			s.cancel()
			s.conn.Close()
		}
	}
	return false
}
