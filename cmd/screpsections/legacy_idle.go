package main

import (
	"bytes"
	"encoding/binary"
	"hash/crc32"
	"io"
	"os"
)

type legacyIdleCorrection struct {
	Offset      int    `json:"removed_empty_command_marker_offset"`
	SourceHash  string `json:"source_sha256"`
	DecoderHash string `json:"decoder_input_sha256"`
}

// The old OpenBW writer emitted a CRC and a zero chunk count after its
// zero-length command word. Standard legacy files go directly to the map size.
func legacyIdleMarker(prefix []byte) (int, bool) {
	le := binary.LittleEndian
	// A single uncompressed magic word, followed by a single header chunk.
	magic := []byte{0xa7, 0x7e, 0x7e, 0x2b, 1, 0, 0, 0, 4, 0, 0, 0, 'r', 'e', 'R', 'S'}
	if len(prefix) < 28 || !bytes.Equal(prefix[:16], magic) || le.Uint32(prefix[20:24]) != 1 {
		return 0, false
	}
	encodedHeader := le.Uint32(prefix[24:28])
	if encodedHeader == 0 || encodedHeader > 633 {
		return 0, false
	}
	p := 28 + int(encodedHeader)
	// The next two length words each have one four-byte raw chunk.
	wordSection := func(at int) (uint32, bool) {
		if len(prefix) < at+16 || le.Uint32(prefix[at+4:]) != 1 || le.Uint32(prefix[at+8:]) != 4 {
			return 0, false
		}
		value := prefix[at+12 : at+16]
		return le.Uint32(value), le.Uint32(prefix[at:]) == ^crc32.ChecksumIEEE(value)
	}
	commandBytes, ok := wordSection(p)
	marker := p + 16
	if !ok || commandBytes != 0 || len(prefix) < marker+8 || le.Uint64(prefix[marker:]) != 0xffffffff {
		return 0, false
	}
	mapBytes, ok := wordSection(marker + 8)
	mapSection := marker + 24
	if !ok || mapBytes == 0 || len(prefix) < mapSection+8 || uint64(le.Uint32(prefix[mapSection+4:])) != (uint64(mapBytes)+8191)/8192 {
		return 0, false
	}
	return marker, true
}

func legacyIdleInput(path string) ([]byte, *legacyIdleCorrection, error) {
	f, err := os.Open(path)
	if err != nil {
		return nil, nil, err
	}
	defer f.Close()
	prefix, err := io.ReadAll(io.LimitReader(f, 28+633+16+8+16+8))
	if err != nil {
		return nil, nil, err
	}
	marker, ok := legacyIdleMarker(prefix)
	if !ok {
		return nil, nil, nil
	}
	rest, err := io.ReadAll(f)
	if err != nil {
		return nil, nil, err
	}
	data := append(prefix, rest...)
	sourceHash := sha256Hex(data)
	data = append(data[:marker], data[marker+8:]...)
	return data, &legacyIdleCorrection{Offset: marker, SourceHash: sourceHash, DecoderHash: sha256Hex(data)}, nil
}
