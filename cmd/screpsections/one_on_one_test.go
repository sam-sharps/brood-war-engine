package main

import (
	"encoding/hex"
	"testing"

	"github.com/icza/screp/repparser"
)

func TestOneOnOneRawSettingsPreservePhysicalSlots(t *testing.T) {
	const settings = "0400010000000000070101020200010000010000000000320000000000000000"
	raw := make([]byte, repparser.SectionHeader.Size)
	want, err := hex.DecodeString(settings)
	if err != nil {
		t.Fatal(err)
	}
	copy(raw[0x3c:], want[:4])
	copy(raw[0x81:], want)
	for slot, controller := range []byte{8, 2, 0, 2, 8, 8, 0, 0} {
		raw[0xa1+slot*36+8] = controller
	}
	raw[0xa1+3*36+10] = 2
	got, err := extractOneOnOneHeader(raw)
	if err != nil || got == nil {
		t.Fatalf("raw One on One header: %v, %v", got, err)
	}
	if got.HeaderSHA256 != sha256Hex(raw) || got.OuterMode != "04000100" || got.Settings != settings ||
		got.Controllers != [8]byte{8, 2, 0, 2, 8, 8, 0, 0} || got.Forces != [8]byte{0, 0, 0, 2, 0, 0, 0, 0} {
		t.Fatalf("lost physical slot, raw force or mode settings: %+v", got)
	}
	raw[0x3c] = 2
	got, err = extractOneOnOneHeader(raw)
	if got != nil || err != nil {
		t.Fatal("the embedded block must not opt an outer Melee header into One on One")
	}
}
