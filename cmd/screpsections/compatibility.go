package main

import (
	"bytes"
	"encoding/binary"
	"encoding/hex"
	"fmt"
	"io"

	"github.com/icza/screp/repparser"
	"github.com/icza/screp/repparser/repdecoder"
)

type compatibilityMetadata struct {
	SchemaVersion string                 `json:"schema_version"`
	OneOnOne      *oneOnOneHeader        `json:"one_on_one,omitempty"`
	LMTS          *limitsMetadata        `json:"lmts"`
	BFIX          *bugfixMetadata        `json:"bfix"`
	GCFG          *gameConfigMetadata    `json:"gcfg"`
	Sbat          *shieldBatteryMetadata `json:"sbat,omitempty"`
}

type rawPayload struct {
	Bytes  int    `json:"payload_bytes"`
	Hex    string `json:"raw_payload_hex"`
	SHA256 string `json:"payload_sha256"`
}

type replayCapacities struct {
	Images      uint32 `json:"images"`
	Sprites     uint32 `json:"sprites"`
	LoneSprites uint32 `json:"lone_sprites"`
	Units       uint32 `json:"units"`
	Bullets     uint32 `json:"bullets"`
	Orders      uint32 `json:"orders"`
	FogSprites  uint32 `json:"fog_sprites"`
}

type limitsMetadata struct {
	rawPayload
	Capacities replayCapacities `json:"capacities"`
}

type bugfixMetadata struct {
	rawPayload
	Flags uint32 `json:"flags"`
}

type gameConfigMetadata struct {
	rawPayload
	Build             uint32 `json:"build"`
	CompatibilityByte uint8  `json:"compatibility_byte_0x10"`
}

type shieldBatteryMetadata struct {
	rawPayload
	FormatVersion        uint16  `json:"format_version"`
	StarCraftExeBuild    uint32  `json:"starcraft_exe_build"`
	ShieldBatteryVersion string  `json:"shieldbattery_version"`
	GameLogicVersion     *uint16 `json:"game_logic_version"`
	DisabledLogicFixes   *uint32 `json:"disabled_logic_fixes"`
	RandomPicks          *uint8  `json:"random_picks"`
}

func decodeShieldBattery(data []byte) (*shieldBatteryMetadata, error) {
	// The publisher only appends fields to Sbat. A newer version must still
	// carry every known field. Preserve its complete payload as well.
	if len(data) < 2 {
		return nil, fmt.Errorf("Sbat: missing format version")
	}
	le := binary.LittleEndian
	version := le.Uint16(data)
	minSizes := [...]int{0x56, 0x58, 0x5c, 0x5d}
	minSize := minSizes[min(int(version), len(minSizes)-1)]
	if len(data) < minSize {
		return nil, fmt.Errorf("Sbat format %d: got %d bytes, need at least %d", version, len(data), minSize)
	}
	versionText, _, _ := bytes.Cut(data[0x06:0x16], []byte{0})
	sb := &shieldBatteryMetadata{
		rawPayload: payloadMetadata(data), FormatVersion: version,
		StarCraftExeBuild: le.Uint32(data[0x02:]), ShieldBatteryVersion: string(versionText),
	}
	if version >= 1 {
		value := le.Uint16(data[0x56:])
		sb.GameLogicVersion = &value
	}
	if version >= 2 {
		value := le.Uint32(data[0x58:])
		sb.DisabledLogicFixes = &value
	}
	if version >= 3 {
		sb.RandomPicks = &data[0x5c]
	}
	return sb, nil
}

func payloadMetadata(data []byte) rawPayload {
	return rawPayload{Bytes: len(data), Hex: hex.EncodeToString(data), SHA256: sha256Hex(data)}
}

func readCompatibility(path string) (metadata *compatibilityMetadata, err error) {
	// The upstream decoder may panic on invalid encoded lengths. Ingestion must
	// fail, not downgrade a malformed replay to absent compatibility metadata.
	defer func() {
		if p := recover(); p != nil {
			metadata = nil
			err = fmt.Errorf("malformed replay section: %v", p)
		}
	}()
	dec, err := repdecoder.NewFromFile(path)
	if err != nil {
		return nil, err
	}
	defer dec.Close()
	return decodeCompatibility(dec)
}

func decodeCompatibility(dec repdecoder.Decoder) (*compatibilityMetadata, error) {
	metadata := &compatibilityMetadata{SchemaVersion: "replay_compatibility.v0"}
	for _, section := range repparser.Sections {
		if err := dec.NewSection(); err != nil {
			if err == repdecoder.ErrNoMoreSections && section == repparser.SectionPlayerNames {
				return metadata, nil // Legacy replays have no modern sections.
			}
			return nil, fmt.Errorf("section %d: %w", section.ID, err)
		}
		size := section.Size
		if size == 0 {
			data, _, err := dec.Section(4)
			if err != nil {
				return nil, fmt.Errorf("section %d length: %w", section.ID, err)
			}
			if len(data) != 4 {
				return nil, fmt.Errorf("section %d: invalid length payload", section.ID)
			}
			size = int32(binary.LittleEndian.Uint32(data))
			if size < 0 {
				return nil, fmt.Errorf("section %d: negative length", section.ID)
			}
		}
		raw, _, err := dec.Section(size)
		if err != nil {
			return nil, fmt.Errorf("section %d: %w", section.ID, err)
		}
		if section == repparser.SectionHeader {
			metadata.OneOnOne, err = extractOneOnOneHeader(raw)
			if err != nil {
				return nil, err
			}
		}
	}

	seen := make(map[int32]bool)
	for {
		if err := dec.NewSection(); err != nil {
			return nil, fmt.Errorf("modern section: %w", err)
		}
		data, id, err := dec.Section(0)
		// A nonzero ID with EOF is a truncated section, not the end of the file.
		if err == io.EOF && id == 0 {
			return metadata, nil
		}
		if err != nil {
			return nil, fmt.Errorf("modern section %#x: %w", id, err)
		}
		section := repparser.ModernSections[id]
		if section == nil || (section.StrID != "LMTS" && section.StrID != "BFIX" && section.StrID != "GCFG" && section.StrID != "Sbat") {
			continue
		}
		if seen[id] {
			return nil, fmt.Errorf("duplicate %s section", section.StrID)
		}
		seen[id] = true
		if section.StrID == "Sbat" {
			metadata.Sbat, err = decodeShieldBattery(data)
			if err != nil {
				return nil, err
			}
			continue
		}
		if len(data) != int(section.Size) {
			return nil, fmt.Errorf("%s: got %d payload bytes, expected %d", section.StrID, len(data), section.Size)
		}
		payload := payloadMetadata(data)
		le := binary.LittleEndian
		switch section.StrID {
		case "LMTS":
			metadata.LMTS = &limitsMetadata{payload, replayCapacities{
				Images: le.Uint32(data[0x00:]), Sprites: le.Uint32(data[0x04:]),
				LoneSprites: le.Uint32(data[0x08:]), Units: le.Uint32(data[0x0c:]),
				Bullets: le.Uint32(data[0x10:]), Orders: le.Uint32(data[0x14:]),
				FogSprites: le.Uint32(data[0x18:]),
			}}
		case "BFIX":
			metadata.BFIX = &bugfixMetadata{payload, le.Uint32(data)}
		case "GCFG":
			// Verified offsets in ShieldBattery's ReplayGcfg; retain all other
			// bytes without assigning undocumented meanings to them.
			metadata.GCFG = &gameConfigMetadata{payload, le.Uint32(data[0x04:]), data[0x10]}
		}
	}
}
