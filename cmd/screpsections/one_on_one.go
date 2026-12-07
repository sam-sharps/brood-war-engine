package main

import (
	"encoding/binary"
	"encoding/hex"
	"fmt"
	"os"

	"github.com/icza/screp/repparser"
	"github.com/icza/screp/repparser/repdecoder"
)

// The parser can derive Team for display. Preserve the raw competitive slots
// and both copies of the mode so callers can identify the original game rules.
type oneOnOneHeader struct {
	HeaderSHA256 string   `json:"header_sha256"`
	OuterMode    string   `json:"mode_subtype_hex"`
	Settings     string   `json:"settings_hex"`
	Controllers  [8]uint8 `json:"controllers"`
	Forces       [8]uint8 `json:"forces"`
}

func extractOneOnOneHeader(raw []byte) (*oneOnOneHeader, error) {
	if len(raw) != int(repparser.SectionHeader.Size) {
		return nil, fmt.Errorf("expected %d replay header bytes, got %d", repparser.SectionHeader.Size, len(raw))
	}
	if binary.LittleEndian.Uint16(raw[0x3c:]) != 4 {
		return nil, nil
	}
	result := &oneOnOneHeader{
		HeaderSHA256: sha256Hex(raw),
		OuterMode:    hex.EncodeToString(raw[0x3c:0x40]),
		Settings:     hex.EncodeToString(raw[0x81:0xa1]),
	}
	for i := range result.Controllers {
		slot := raw[0xa1+i*36:]
		result.Controllers[i] = slot[8]
		result.Forces[i] = slot[10]
	}
	return result, nil
}

// Bind the small standalone readback to the same immutable bytes it decodes.
// This also works for older packages that did not retain raw header settings.
type oneOnOneSource struct {
	ReplaySHA256 string          `json:"replay_sha256"`
	OneOnOne     *oneOnOneHeader `json:"one_on_one"`
}

func readOneOnOneSource(path string) (result *oneOnOneSource, err error) {
	defer func() {
		if reason := recover(); reason != nil {
			result, err = nil, fmt.Errorf("invalid replay header: %v", reason)
		}
	}()
	raw, err := os.ReadFile(path)
	if err != nil {
		return nil, err
	}
	dec := repdecoder.New(raw)
	defer dec.Close()
	for _, section := range repparser.Sections[:2] {
		if err := dec.NewSection(); err != nil {
			return nil, err
		}
		b, _, err := dec.Section(section.Size)
		if err != nil {
			return nil, err
		}
		if section == repparser.SectionHeader {
			header, err := extractOneOnOneHeader(b)
			if err != nil {
				return nil, err
			}
			return &oneOnOneSource{ReplaySHA256: sha256Hex(raw), OneOnOne: header}, nil
		}
	}
	return nil, fmt.Errorf("replay header not found")
}
