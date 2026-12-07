//go:build js && wasm

package main

import (
	"fmt"
	"io"
	"log"
	"strings"
	"syscall/js"
	"unicode"

	"github.com/icza/screp/repparser"
	"github.com/icza/screp/repparser/repdecoder"
)

// Decode the original replay in the browser with the native viewer's reader
// and playback plan. All bytes stay in the worker that opened the user's file.
func decodeFile(raw []byte) (input []byte, players []any, mapName string, err error) {
	defer func() {
		if fault := recover(); fault != nil {
			err = fmt.Errorf("invalid replay: %v", fault)
		}
	}()
	if offset, ok := legacyIdleMarker(raw); ok {
		raw = append(raw[:offset], raw[offset+8:]...)
	}
	decoder := repdecoder.New(raw)
	defer decoder.Close()
	metadata, err := decodeCompatibility(decoder)
	if err != nil {
		return nil, nil, "", err
	}
	r, err := repparser.ParseConfig(raw, repparser.Config{Commands: true, MapData: true, Debug: true, Logger: log.New(io.Discard, "", 0)})
	if err != nil {
		return nil, nil, "", err
	}
	if r.Header == nil || r.Commands == nil || r.Commands.Debug == nil || r.MapData == nil || r.MapData.Debug == nil {
		return nil, nil, "", fmt.Errorf("missing replay header, map or commands")
	}
	if (r.Limits == nil) != (metadata.LMTS == nil) || (r.Limits != nil && r.Limits.Units != metadata.LMTS.Capacities.Units) {
		return nil, nil, "", fmt.Errorf("inconsistent replay unit limit")
	}
	plan, err := prepareBrowser(r, metadata)
	if err != nil {
		return nil, nil, "", err
	}
	input, err = plan.input(r)
	if err != nil {
		return nil, nil, "", err
	}
	for _, p := range plan.players {
		players = append(players, map[string]any{"slot": p["slot"], "name": p["name"]})
	}
	return input, players, strings.Map(func(c rune) rune {
		if unicode.IsControl(c) {
			return -1
		}
		return c
	}, r.Header.Map), nil
}

func main() {
	js.Global().Set("decodeBroodWarReplay", js.FuncOf(func(this js.Value, args []js.Value) any {
		raw := make([]byte, args[0].Length())
		js.CopyBytesToGo(raw, args[0])
		input, players, name, err := decodeFile(raw)
		if err != nil {
			return map[string]any{"error": err.Error()}
		}
		out := js.Global().Get("Uint8Array").New(len(input))
		js.CopyBytesToJS(out, input)
		return map[string]any{"bytes": out, "players": players, "map": name}
	}))
	select {}
}
