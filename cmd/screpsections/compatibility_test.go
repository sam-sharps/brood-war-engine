package main

import (
	"encoding/binary"
	"encoding/json"
	"hash/crc32"
	"os"
	"path/filepath"
	"strings"
	"testing"

	"github.com/icza/screp/repparser"
)

func compatibilityFixture(t *testing.T, data []byte) string {
	t.Helper()
	path := filepath.Join(t.TempDir(), "fixture.rep")
	if err := os.WriteFile(path, data, 0o600); err != nil {
		t.Fatal(err)
	}
	return path
}

func TestCompatibilityAbsentAndZero(t *testing.T) {
	base := modernTestBase(t)
	for _, compressed := range []bool{false, true} {
		t.Run(map[bool]string{false: "raw", true: "compressed"}[compressed], func(t *testing.T) {
			for _, present := range []bool{false, true} {
				data := append([]byte(nil), base...)
				if present {
					for id, size := range map[string]int{"LMTS": 28, "BFIX": 8, "GCFG": 25} {
						data = append(data, testModernSection(t, id, make([]byte, size), compressed)...)
					}
				}
				got, err := readCompatibility(compatibilityFixture(t, data))
				if err != nil {
					t.Fatal(err)
				}
				if (got.LMTS != nil) != present || (got.BFIX != nil) != present || (got.GCFG != nil) != present {
					t.Fatalf("section presence lost: %+v", got)
				}
				if present && (got.LMTS.Capacities != (replayCapacities{}) || got.BFIX.Flags != 0 || got.GCFG.Build != 0 || got.GCFG.CompatibilityByte != 0) {
					t.Fatalf("zero metadata changed: %+v", got)
				}
				if !present {
					encoded, err := json.Marshal(got)
					if err != nil {
						t.Fatal(err)
					}
					if string(encoded) != `{"schema_version":"replay_compatibility.v0","lmts":null,"bfix":null,"gcfg":null}` {
						t.Fatalf("absent sections must remain null: %s", encoded)
					}
				}
			}
		})
	}
}

func TestLegacyCompatibilityAbsent(t *testing.T) {
	rawSection := func(payload []byte) []byte {
		data := testSection(t, payload, false)
		binary.LittleEndian.PutUint32(data, ^crc32.ChecksumIEEE(payload))
		return data
	}
	data := rawSection([]byte("reRS"))
	data = append(data, rawSection(make([]byte, 0x279))...)
	// Empty command and map sections have length sections but no data section.
	data = append(data, rawSection(make([]byte, 4))...)
	data = append(data, rawSection(make([]byte, 4))...)
	got, err := readCompatibility(compatibilityFixture(t, data))
	if err != nil {
		t.Fatal(err)
	}
	if got.LMTS != nil || got.BFIX != nil || got.GCFG != nil || got.Sbat != nil {
		t.Fatalf("legacy replay acquired compatibility sections: %+v", got)
	}
}

func TestShieldBatterySections(t *testing.T) {
	base := modernTestBase(t)
	cases := []struct {
		size          int
		versionText   string
		format, logic uint16
		build         uint32
	}{
		{0x58, "8.1.0", 1, 2, 10145},
		{0x5d, "12.3.1", 3, 6, 13515},
	}
	for _, c := range cases {
		payload := make([]byte, c.size)
		binary.LittleEndian.PutUint16(payload, c.format)
		binary.LittleEndian.PutUint32(payload[2:], c.build)
		copy(payload[6:0x16], c.versionText)
		binary.LittleEndian.PutUint16(payload[0x56:], c.logic)
		if c.format == 3 {
			binary.LittleEndian.PutUint32(payload[0x58:], 1)
			payload[0x5c] = 10
		}
		section := binary.LittleEndian.AppendUint32([]byte("Sbat"), uint32(len(payload)))
		section = append(section, payload...)
		data := append(append([]byte(nil), base...), section...)
		replay, err := repparser.Parse(data)
		if err != nil {
			t.Fatal(err)
		}
		if replay.ShieldBattery == nil || replay.ShieldBattery.StarCraftExeBuild != c.build {
			t.Fatalf("screp reported the wrong StarCraft build: %+v", replay.ShieldBattery)
		}
		meta, err := readCompatibility(compatibilityFixture(t, data))
		if err != nil {
			t.Fatal(err)
		}
		sb := meta.Sbat
		if sb == nil || sb.rawPayload != payloadMetadata(payload) || sb.FormatVersion != c.format ||
			sb.ShieldBatteryVersion != c.versionText || sb.StarCraftExeBuild != c.build ||
			sb.GameLogicVersion == nil || *sb.GameLogicVersion != c.logic {
			t.Fatalf("incorrect Sbat metadata: %+v", sb)
		}
		if c.format == 1 && (sb.DisabledLogicFixes != nil || sb.RandomPicks != nil) {
			t.Fatal("format 1 acquired later fields")
		}
		if c.format == 3 && (sb.DisabledLogicFixes == nil || *sb.DisabledLogicFixes != 1 ||
			sb.RandomPicks == nil || *sb.RandomPicks != 10) {
			t.Fatalf("incorrect format 3 fields: %+v", sb)
		}
		if _, err := readCompatibility(compatibilityFixture(t, append(data, section...))); err == nil || !strings.Contains(err.Error(), "duplicate Sbat") {
			t.Fatalf("expected duplicate Sbat error, got %v", err)
		}
	}
}

func TestShieldBatteryVersionedFields(t *testing.T) {
	for format, size := range []int{0x56, 0x58, 0x5c, 0x5d, 0x5f} {
		data := make([]byte, size)
		binary.LittleEndian.PutUint16(data, uint16(format))
		if format == 4 {
			copy(data[0x5d:], []byte{0xba, 0x7a})
		}
		sb, err := decodeShieldBattery(data)
		if err != nil {
			t.Fatal(err)
		}
		if sb.rawPayload != payloadMetadata(data) || (sb.GameLogicVersion != nil) != (format >= 1) ||
			(sb.DisabledLogicFixes != nil) != (format >= 2) || (sb.RandomPicks != nil) != (format >= 3) {
			t.Fatalf("format %d lost payload bytes or field presence: %+v", format, sb)
		}
		if (sb.GameLogicVersion != nil && *sb.GameLogicVersion != 0) || (sb.DisabledLogicFixes != nil && *sb.DisabledLogicFixes != 0) ||
			(sb.RandomPicks != nil && *sb.RandomPicks != 0) {
			t.Fatalf("format %d changed a recorded zero: %+v", format, sb)
		}
		minSize := min(size, 0x5d)
		for cut := 0; cut < minSize; cut++ {
			if _, err := decodeShieldBattery(data[:cut]); err == nil {
				t.Fatalf("accepted format %d missing required bytes at length %d", format, cut)
			}
		}
	}
}

func TestCompatibilityRejectsMalformedAndDuplicateSections(t *testing.T) {
	base := modernTestBase(t)
	for id, size := range map[string]int{"LMTS": 28, "BFIX": 8, "GCFG": 25} {
		t.Run(id, func(t *testing.T) {
			valid := testModernSection(t, id, make([]byte, size), false)
			cases := map[string][]byte{
				"empty_payload": testModernSection(t, id, nil, false),
				"short_payload": testModernSection(t, id, make([]byte, size-1), false),
				"long_payload":  testModernSection(t, id, make([]byte, size+1), false),
				"duplicate":     append(append([]byte(nil), valid...), valid...),
			}
			badZlib := testModernSection(t, id, make([]byte, size), false)
			copy(badZlib[20:], []byte{0x78, 0x9c, 0xff, 0xff, 0xff})
			cases["bad_zlib"] = badZlib
			badChunkLength := append([]byte(nil), valid...)
			binary.LittleEndian.PutUint32(badChunkLength[16:], 0xffffffff)
			cases["negative_chunk_length"] = badChunkLength
			for name, suffix := range cases {
				t.Run(name, func(t *testing.T) {
					data := append(append([]byte(nil), base...), suffix...)
					if _, err := readCompatibility(compatibilityFixture(t, data)); err == nil {
						t.Fatal("malformed or duplicate section accepted")
					} else if name == "duplicate" && !strings.Contains(err.Error(), "duplicate "+id) {
						t.Fatalf("expected duplicate error, got %v", err)
					}
				})
			}
			for cut := 1; cut < len(valid); cut++ {
				data := append(append([]byte(nil), base...), valid[:cut]...)
				if _, err := readCompatibility(compatibilityFixture(t, data)); err == nil {
					t.Fatalf("truncated section accepted at byte %d", cut)
				}
			}
		})
	}
}

func TestCompatibilityPreservesUnknownPayloadBytes(t *testing.T) {
	base := modernTestBase(t)
	bfix := []byte{4, 0, 0, 0, 0xde, 0xad, 0xbe, 0xef}
	gcfg := make([]byte, 25)
	for i := range gcfg {
		gcfg[i] = byte(i)
	}
	binary.LittleEndian.PutUint32(gcfg[4:], 13515)
	gcfg[0x10] = 5
	data := append(base, testModernSection(t, "BFIX", bfix, true)...)
	data = append(data, testModernSection(t, "GCFG", gcfg, true)...)
	got, err := readCompatibility(compatibilityFixture(t, data))
	if err != nil {
		t.Fatal(err)
	}
	if got.BFIX.Flags != 4 || got.GCFG.Build != 13515 || got.GCFG.CompatibilityByte != 5 {
		t.Fatalf("verified fields changed: %+v", got)
	}
	if got.BFIX.rawPayload != payloadMetadata(bfix) || got.GCFG.rawPayload != payloadMetadata(gcfg) {
		t.Fatal("opaque payload bytes changed")
	}
}
