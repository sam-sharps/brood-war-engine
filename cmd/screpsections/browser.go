//go:build !js

package main

import (
	"encoding/binary"
	"encoding/json"
	"fmt"
	"os"
	"path/filepath"
	"strconv"
	"strings"
	"syscall"
	"unicode"

	"github.com/icza/screp/rep"
	"github.com/icza/screp/rep/repcmd"
)

func browse(r *rep.Replay, c *compatibilityMetadata, renderer, assets, dir, commands, chk, webInput string) error {
	plan, err := prepareBrowser(r, c)
	if err != nil {
		return err
	}
	if webInput != "" {
		input, err := plan.input(r)
		if err != nil {
			return err
		}
		return os.WriteFile(webInput, input, 0644)
	}
	h := r.Header
	var args []string
	var labels strings.Builder
	unitNames := make([]string, 256)
	for i := range unitNames {
		unitNames[i] = repcmd.UnitByID(uint16(i)).Name
		fmt.Fprintln(&labels, unitNames[i])
	}
	for i := 0; i < 256; i++ {
		fmt.Fprintln(&labels, repcmd.OrderByID(byte(i)).Name)
	}
	for i := 0; i < 256; i++ {
		fmt.Fprintln(&labels, repcmd.TechByID(byte(i)).Name)
	}
	for i := 0; i < 256; i++ {
		name, _, _ := strings.Cut(repcmd.UpgradeByID(byte(i)).Name, " (")
		fmt.Fprintln(&labels, name)
	}
	labelFile := filepath.Join(dir, "labels.txt")
	if err := os.WriteFile(labelFile, []byte(labels.String()), 0600); err != nil {
		return err
	}
	mode := "directory"
	if _, err := os.Stat(filepath.Join(assets, ".build.info")); err == nil {
		mode = "casc"
	}
	args = append(args, renderer, "--serve", "--browser-labels", labelFile, "--browser-last-frame", strconv.Itoa(int(h.Frames)-1),
		"--map-chk", chk, "--commands-bin", commands, "--players", strings.Join(plan.specs, ","),
		"--random-seed", strconv.FormatUint(uint64(binary.LittleEndian.Uint32(h.Debug.Data[8:12])), 10),
		"--asset-mode", mode, "--data-dir", assets, "--replay-input-profile", plan.profile,
		"--out", filepath.Join(dir, "frame.rgba"), "--snapshot-interval", "720", "--snapshot-budget-mb", "1024")
	args = append(args, plan.capacities...)
	ready := map[string]any{"ok": true, "event": "ready", "map": strings.Map(func(c rune) rune {
		if unicode.IsControl(c) {
			return -1
		}
		return c
	}, h.Map),
		"lastFrame": int(h.Frames) - 1, "width": plan.width, "height": plan.height, "players": plan.players, "starts": plan.starts, "unitNames": unitNames}
	if err := json.NewEncoder(os.Stdout).Encode(ready); err != nil {
		return err
	}
	// Replace ourselves to ensure closing the UI's process stops the worker,
	// including when a different replay opens during a long seek.
	return syscall.Exec(renderer, args, os.Environ())
}
