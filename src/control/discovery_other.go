//go:build !windows

package main

import "context"

func resolveDevice(context.Context, string) string { return "" }
func neighborMAC(string) string                    { return "" }
func (e *endpoint) advertise()                     {}
