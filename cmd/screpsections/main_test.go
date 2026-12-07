package main

import (
	"bytes"
	"compress/zlib"
	"encoding/binary"
	"encoding/json"
	"os"
	"os/exec"
	"path/filepath"
	"reflect"
	"testing"

	"github.com/icza/screp/rep"
	"github.com/icza/screp/repparser"
)

func TestRawTrailingChunkAndLimitsExport(t *testing.T) {
	data := modernTestBase(t)
	fixture := compatibilityFixture(t, data)
	r, err := repparser.ParseFileConfig(fixture, repparser.Config{
		Commands: true, MapData: true, Debug: true,
	})
	if err != nil {
		t.Fatalf("raw trailing 0x78 chunk must parse: %v", err)
	}
	if r.Commands == nil || len(r.Commands.Cmds) == 0 || len(r.Commands.ParseErrCmds) != 0 {
		t.Fatal("expected commands without parse errors")
	}
	wantSeed := binary.LittleEndian.Uint32(r.Header.Debug.Data[0x08:0x0c])

	bin := filepath.Join(t.TempDir(), "screpsections")
	if output, err := exec.Command("go", "build", "-mod=readonly", "-o", bin, ".").CombinedOutput(); err != nil {
		t.Fatalf("build: %v\n%s", err, output)
	}

	for _, tc := range []struct {
		name   string
		limits *rep.Limits
		append bool
	}{
		{name: "absent", limits: r.Limits},
		{name: "declared_zero", limits: &rep.Limits{Units: 0}, append: true},
		{name: "original", limits: &rep.Limits{Units: rep.LimitsUnitsOriginal}, append: true},
		{name: "extended", limits: &rep.Limits{Units: rep.LimitsUnitsExtended}, append: true},
	} {
		t.Run(tc.name, func(t *testing.T) {
			dir := t.TempDir()
			replayPath := filepath.Join(dir, "fixture.rep")
			replayData := data
			if tc.append {
				payload := make([]byte, 0x1c)
				binary.LittleEndian.PutUint32(payload[0x0c:], tc.limits.Units)
				replayData = append(replayData, testModernSection(t, "LMTS", payload, false)...)
			}
			if err := os.WriteFile(replayPath, replayData, 0o600); err != nil {
				t.Fatal(err)
			}
			if output, err := exec.Command(bin, "--replay", replayPath, "--out-dir", dir).CombinedOutput(); err != nil {
				t.Fatalf("export: %v\n%s", err, output)
			}
			manifestBytes, err := os.ReadFile(filepath.Join(dir, "fixture.sections.json"))
			if err != nil {
				t.Fatal(err)
			}
			var got manifest
			if err := json.Unmarshal(manifestBytes, &got); err != nil {
				t.Fatal(err)
			}
			if !reflect.DeepEqual(got.Limits, tc.limits) {
				t.Fatalf("limits = %+v, want %+v", got.Limits, tc.limits)
			}
			if got.Compatibility == nil || (got.Compatibility.LMTS == nil) != (tc.limits == nil) ||
				(tc.limits != nil && got.Compatibility.LMTS.Capacities.Units != tc.limits.Units) {
				t.Fatalf("compatibility limits disagree: %+v", got.Compatibility)
			}
			if got.Header["random_seed"] != float64(wantSeed) {
				t.Fatalf("RNG seed changed: %v, want %d", got.Header["random_seed"], wantSeed)
			}
			for _, section := range []struct {
				info sectionInfo
				want []byte
			}{
				{got.CommandsBin, r.Commands.Debug.Data},
				{got.MapCHK, r.MapData.Debug.Data},
			} {
				actual, err := os.ReadFile(section.info.Path)
				if err != nil {
					t.Fatal(err)
				}
				if !bytes.Equal(actual, section.want) || section.info.SHA256 != sha256Hex(actual) || section.info.Bytes != len(actual) {
					t.Fatalf("section bytes/hash/length changed: %s", section.info.Path)
				}
			}
		})
	}
}

func testSection(t *testing.T, payload []byte, compressed bool) []byte {
	t.Helper()
	chunk := payload
	if compressed {
		var buf bytes.Buffer
		w := zlib.NewWriter(&buf)
		if _, err := w.Write(payload); err != nil {
			t.Fatal(err)
		}
		if err := w.Close(); err != nil {
			t.Fatal(err)
		}
		chunk = buf.Bytes()
	}
	result := make([]byte, 12, 12+len(chunk))
	binary.LittleEndian.PutUint32(result[4:], 1)
	binary.LittleEndian.PutUint32(result[8:], uint32(len(chunk)))
	return append(result, chunk...)
}

func testModernSection(t *testing.T, id string, payload []byte, compressed bool) []byte {
	t.Helper()
	section := testSection(t, payload, compressed)
	header := make([]byte, 8)
	copy(header, id)
	binary.LittleEndian.PutUint32(header[4:], uint32(len(section)))
	return append(header, section...)
}

func modernTestBase(t *testing.T) []byte {
	t.Helper()
	data := testSection(t, []byte("seRS"), false)
	headerData := make([]byte, 0x279)
	binary.LittleEndian.PutUint32(headerData[1:], 128)
	binary.LittleEndian.PutUint32(headerData[8:], 12345)
	header := testSection(t, headerData, true)
	data = binary.LittleEndian.AppendUint32(data, uint32(len(header)))
	data = append(data, header...)
	// An uncompressed frame-120 Keep Alive begins with the same 0x78
	// byte as a zlib stream. Its declared size distinguishes raw data.
	commands := []byte{0x78, 0, 0, 0, 2, 0, 5}
	mapData := []byte{'E', 'R', 'A', ' ', 2, 0, 0, 0, 0, 0}
	for _, payload := range [][]byte{commands, mapData} {
		size := binary.LittleEndian.AppendUint32(nil, uint32(len(payload)))
		data = append(data, testSection(t, size, false)...)
		if len(payload) != 0 {
			data = append(data, testSection(t, payload, false)...)
		}
	}
	return append(data, testSection(t, make([]byte, 12*96), true)...)
}

func TestAbsentLimitsRemainNull(t *testing.T) {
	data, err := json.Marshal(manifest{})
	if err != nil {
		t.Fatal(err)
	}
	var got map[string]json.RawMessage
	if err := json.Unmarshal(data, &got); err != nil {
		t.Fatal(err)
	}
	if string(got["limits"]) != "null" {
		t.Fatalf("absent limits must remain unknown, got %s", got["limits"])
	}
}
