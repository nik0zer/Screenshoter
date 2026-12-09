package main

/*
#cgo LDFLAGS: -ldnsapi -liphlpapi
#include <stdlib.h>
unsigned long resolve_service(const char*);
void *publish_service(const char*);
void unpublish_service(void*);
int neighbor_mac(unsigned long,char*);
*/
import "C"
import (
	"context"
	"crypto/sha256"
	"crypto/x509"
	"encoding/binary"
	"encoding/hex"
	"net"
	"os"
	"path/filepath"
	"time"
	"unsafe"
)

func resolveDevice(ctx context.Context, key string) string {
	if ctx.Err() != nil || !validKey(key) {
		return ""
	}
	c := C.CString(key)
	defer C.free(unsafe.Pointer(c))
	n := C.resolve_service(c)
	if n == 0 || ctx.Err() != nil {
		return ""
	}
	b := make(net.IP, 4)
	binary.LittleEndian.PutUint32(b, uint32(n))
	return b.String()
}
func neighborMAC(ip string) string {
	addr := net.ParseIP(ip).To4()
	if addr == nil {
		return ""
	}
	var out [18]C.char
	if C.neighbor_mac(C.ulong(binary.LittleEndian.Uint32(addr)), &out[0]) == 0 {
		return ""
	}
	return C.GoString(&out[0])
}

// Only a locally paired production client advertises. Discovery exposes no pairing secret or MAC.
func (e *endpoint) advertise() {
	cert, err := x509.ParseCertificate(e.cert.Certificate[0])
	if err != nil {
		return
	}
	h := sha256.Sum256(cert.RawSubjectPublicKeyInfo)
	key := C.CString(hex.EncodeToString(h[:]))
	defer C.free(unsafe.Pointer(key))
	var publication unsafe.Pointer
	ticker := time.NewTicker(5 * time.Second)
	defer ticker.Stop()
	for {
		_, err = os.Stat(filepath.Join(e.dir, "paired.key"))
		if err == nil && publication == nil {
			publication = C.publish_service(key)
		}
		if err != nil && publication != nil {
			C.unpublish_service(publication)
			publication = nil
		}
		<-ticker.C
	}
}
