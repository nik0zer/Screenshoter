package main

/*
#include <stdlib.h>
*/
import "C"
import (
	"net"
	"os"
	"path/filepath"
	"unsafe"
)

var control *endpoint

const port = "49372"

//export ControlInit
func ControlInit(server C.int) C.int {
	role := "supervisor"
	if server != 0 {
		role = "client"
	}
	dir := os.Getenv("LOCALAPPDATA")
	if dir == "" {
		return 0
	}
	var err error
	control, err = newEndpoint(filepath.Join(dir, "Screenshoter", role))
	if err != nil {
		return 0
	}
	address := ":" + port
	if server == 2 {
		address = "127.0.0.1:" + port
	}
	if server != 0 && control.listen(address) != nil {
		return 0
	}
	return 1
}

//export ControlConnect
func ControlConnect(address *C.char) C.int {
	ip := net.ParseIP(C.GoString(address))
	if ip == nil || ip.To4() == nil {
		return 0
	}
	if control.begin(nil, net.JoinHostPort(ip.String(), port)) {
		return 1
	}
	return 0
}

//export ControlApprove
func ControlApprove(id, yes C.int) { control.approve(int(id), yes != 0) }

//export ControlClose
func ControlClose(id C.int) { control.closeSession(int(id)) }

//export ControlForget
func ControlForget() C.int {
	control.closeSession(0)
	err := os.Remove(filepath.Join(control.dir, "paired.key"))
	if err != nil && !os.IsNotExist(err) {
		return 0
	}
	return 1
}

//export ControlSend
func ControlSend(id C.int, msg *C.char) C.int {
	if control.send(int(id), C.GoString(msg)) {
		return 1
	}
	return 0
}

//export ControlPoll
func ControlPoll(id *C.int, buf *C.char, capacity C.int) C.int {
	select {
	case ev := <-control.events:
		s := ev.kind + " " + ev.value
		if len(s)+1 > int(capacity) {
			return 0
		}
		out := unsafe.Slice((*byte)(unsafe.Pointer(buf)), int(capacity))
		copy(out, s)
		out[len(s)] = 0
		*id = C.int(ev.id)
		return 1
	default:
		return 0
	}
}
func main() {}
