package main

import (
	"bytes"
	"encoding/binary"
	"hash/crc32"
	"testing"
)

func TestLegacyIdleMarkerRequiresTheSectionBoundaries(t *testing.T) {
	le := binary.LittleEndian
	section := func(data []byte) []byte {
		out := le.AppendUint32(nil, ^crc32.ChecksumIEEE(data))
		out = le.AppendUint32(out, 1)
		out = le.AppendUint32(out, uint32(len(data)))
		return append(out, data...)
	}
	data := section([]byte("reRS"))
	data = append(data, section(make([]byte, 633))...)
	data = append(data, section(make([]byte, 4))...)
	offset := len(data)
	data = le.AppendUint64(data, 0xffffffff)
	data = append(data, section(le.AppendUint32(nil, 4))...)
	data = append(data, section([]byte("maps"))...)
	if actual, ok := legacyIdleMarker(data); !ok || actual != offset {
		t.Fatalf("empty marker offset %d, found %t, want %d", actual, ok, offset)
	}
	ordinary := append(bytes.Clone(data[:offset]), data[offset+8:]...)
	if _, ok := legacyIdleMarker(ordinary); ok {
		t.Fatal("canonical empty section must remain unchanged")
	}
	for _, n := range []int{0, 24, offset - 16, offset - 8, offset, offset + 4, offset + 8, offset + 20, offset + 28} {
		other := bytes.Clone(data)
		other[n] ^= 1
		if _, ok := legacyIdleMarker(other); ok {
			t.Errorf("unrelated section at byte %d accepted as an old empty marker", n)
		}
	}
	for n := 0; n < offset+32; n++ {
		if _, ok := legacyIdleMarker(data[:n]); ok {
			t.Fatalf("truncated prefix of %d bytes accepted", n)
		}
	}
}
