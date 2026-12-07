//go:build !js

package main

import (
	"encoding/binary"
	"encoding/json"
	"flag"
	"fmt"
	"io"
	"log"
	"os"
	"path/filepath"
	"strings"
	"time"

	"github.com/icza/screp/rep"
	"github.com/icza/screp/repparser"
)

type sectionInfo struct {
	Path   string `json:"path"`
	Bytes  int    `json:"bytes"`
	SHA256 string `json:"sha256"`
}

type manifest struct {
	SchemaVersion string                 `json:"schema_version"`
	GeneratedAt   string                 `json:"generated_at"`
	Replay        string                 `json:"replay"`
	CommandsBin   sectionInfo            `json:"commands_bin"`
	MapCHK        sectionInfo            `json:"map_chk"`
	Header        map[string]interface{} `json:"header"`
	Limits        *rep.Limits            `json:"limits"`
	Compatibility *compatibilityMetadata `json:"compatibility"`
	LegacyIdle    *legacyIdleCorrection  `json:"legacy_idle_input,omitempty"`
}

func writeSection(path string, data []byte) (sectionInfo, error) {
	if err := os.MkdirAll(filepath.Dir(path), 0o755); err != nil {
		return sectionInfo{}, err
	}
	if err := os.WriteFile(path, data, 0o644); err != nil {
		return sectionInfo{}, err
	}
	return sectionInfo{Path: path, Bytes: len(data), SHA256: sha256Hex(data)}, nil
}

func main() {
	replayPath := flag.String("replay", "", "replay file to inspect")
	outDir := flag.String("out-dir", "artifacts/sections", "output directory")
	emitLegacyIdle := flag.Bool("emit-legacy-idle-input", false, "write corrected decoder input to stdout only for a historical OpenBW empty-command replay")
	headerOnly := flag.Bool("one-on-one-header", false, "print SHA-bound One on One game settings from the original replay header")
	browseFile := flag.String("browse-replay", "", "open a replay for the native replay browser")
	webInput := flag.String("browser-input", "", "export validated browser playback sections to this file instead of starting a renderer")
	renderer := flag.String("renderer", "", "replay browser rendering executable")
	assets := flag.String("assets", "", "directory containing the browser's game assets")
	workDir := flag.String("work-dir", "", "private temporary directory for a browser session")
	flag.Parse()
	if *browseFile != "" {
		if *workDir == "" || (*webInput == "" && (*renderer == "" || *assets == "")) {
			log.Fatal("--browse-replay requires --renderer, --assets and --work-dir")
		}
		*replayPath, *outDir = *browseFile, *workDir
	}
	if *replayPath == "" {
		log.Fatal("--replay is required")
	}

	if *headerOnly {
		source, err := readOneOnOneSource(*replayPath)
		if err != nil {
			log.Fatal(err)
		}
		if err := json.NewEncoder(os.Stdout).Encode(source); err != nil {
			log.Fatal(err)
		}
		return
	}

	decoderInput, correction, err := legacyIdleInput(*replayPath)
	if err != nil {
		log.Fatal(err)
	}
	if *emitLegacyIdle {
		if correction != nil {
			if _, err := os.Stdout.Write(decoderInput); err != nil {
				log.Fatal(err)
			}
		}
		return
	}
	compatibility, err := readCompatibility(*replayPath)
	if err != nil {
		log.Fatal(err)
	}
	discardLogger := log.New(io.Discard, "", 0)
	cfg := repparser.Config{
		Commands: true,
		MapData:  true,
		Debug:    true,
		Logger:   discardLogger,
	}
	var rep *rep.Replay
	if correction == nil {
		rep, err = repparser.ParseFileConfig(*replayPath, cfg)
	} else {
		rep, err = repparser.ParseConfig(decoderInput, cfg)
	}
	if err != nil {
		log.Fatal(err)
	}
	if rep.Commands == nil || rep.Commands.Debug == nil {
		log.Fatal("commands debug data not available")
	}
	if rep.MapData == nil || rep.MapData.Debug == nil {
		log.Fatal("map data debug data not available")
	}
	if rep.Header.Debug == nil || len(rep.Header.Debug.Data) < 0x0c {
		log.Fatal("header debug data does not contain the replay random seed")
	}
	if (rep.Limits == nil) != (compatibility.LMTS == nil) ||
		(rep.Limits != nil && rep.Limits.Units != compatibility.LMTS.Capacities.Units) {
		log.Fatal("parsed replay limits do not match LMTS compatibility metadata")
	}

	stem := strings.TrimSuffix(filepath.Base(*replayPath), filepath.Ext(*replayPath))
	commandsInfo, err := writeSection(
		filepath.Join(*outDir, stem+".commands.bin"),
		rep.Commands.Debug.Data,
	)
	if err != nil {
		log.Fatal(err)
	}
	mapInfo, err := writeSection(
		filepath.Join(*outDir, stem+".chk"),
		rep.MapData.Debug.Data,
	)
	if err != nil {
		log.Fatal(err)
	}

	header := map[string]interface{}{
		"version": rep.Header.Version,
		"frames":  rep.Header.Frames,
		// StarCraft uses this legacy header word both as the recorded start
		// timestamp and as the deterministic gameplay RNG seed.
		"random_seed": binary.LittleEndian.Uint32(rep.Header.Debug.Data[0x08:0x0c]),
		"map":         rep.Header.Map,
		"speed":       fmt.Sprint(rep.Header.Speed),
		"type":        fmt.Sprint(rep.Header.Type),
		"players":     len(rep.Header.Players),
	}
	if *browseFile != "" {
		if err := browse(rep, compatibility, *renderer, *assets, *workDir, commandsInfo.Path, mapInfo.Path, *webInput); err != nil {
			log.Fatal(err)
		}
		return
	}
	if rep.Header.Version == "-1.16" && (rep.Header.Type.ID == 2 || rep.Header.Type.ID == 4) {
		const colorOffset = 0x251
		var indices [8]uint32
		if len(rep.Header.Debug.Data) < colorOffset+4*len(indices) {
			log.Fatal("legacy replay header is missing player color indices")
		}
		for i := range indices {
			indices[i] = binary.LittleEndian.Uint32(rep.Header.Debug.Data[colorOffset+i*4:])
		}
		header["legacy_player_color_indices"] = indices
	}
	m := manifest{
		SchemaVersion: "screp_raw_sections.v0",
		GeneratedAt:   time.Now().UTC().Format(time.RFC3339Nano),
		Replay:        *replayPath,
		CommandsBin:   commandsInfo,
		MapCHK:        mapInfo,
		Header:        header,
		Limits:        rep.Limits,
		Compatibility: compatibility,
		LegacyIdle:    correction,
	}
	outPath := filepath.Join(*outDir, stem+".sections.json")
	b, err := json.MarshalIndent(m, "", "  ")
	if err != nil {
		log.Fatal(err)
	}
	if err := os.WriteFile(outPath, append(b, '\n'), 0o644); err != nil {
		log.Fatal(err)
	}
	fmt.Printf("wrote %s\n", outPath)
}
