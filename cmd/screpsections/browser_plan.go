package main

import (
	"bytes"
	"encoding/binary"
	"fmt"
	"github.com/icza/screp/rep"
	"github.com/icza/screp/rep/repcore"
)

// Map dimensions and classic player-color permutations come from the map that
// the engine actually loads. Some replay headers give a different map size.
func browserMap(data []byte) (width, height int, colors [8]byte, err error) {
	var version uint16
	for len(data) >= 8 {
		chunk := string(data[:4])
		size := binary.LittleEndian.Uint32(data[4:8])
		data = data[8:]
		if uint64(size) > uint64(len(data)) {
			break
		}
		n := int(size)
		switch chunk {
		case "DIM ":
			if n >= 4 {
				width = int(binary.LittleEndian.Uint16(data)) * 32
				height = int(binary.LittleEndian.Uint16(data[2:])) * 32
			}
		case "VER ":
			if n >= 2 {
				version = binary.LittleEndian.Uint16(data)
			}
		case "COLR":
			if n >= 8 {
				copy(colors[:], data[:8])
			}
		}
		data = data[n:]
	}
	if version == 59 || version == 63 {
		for i := range colors {
			colors[i] = byte(i)
		}
	}
	if width == 0 || height == 0 {
		err = fmt.Errorf("the replay map contains no playable dimensions")
	}
	return
}

func browserCapacityArgs(c *compatibilityMetadata) ([]string, error) {
	if c.LMTS == nil {
		return nil, nil
	}
	v := c.LMTS.Capacities
	var args []string
	for _, setting := range []struct {
		recorded, classic, modern uint32
		option, profile           string
	}{
		{v.Units, 1700, 3400, "unit-capacity", "remastered-3400"},
		{v.Bullets, 100, 400, "projectile-capacity", "remastered-400"},
		{v.Sprites, 2500, 5000, "visual-capacity", "remastered-5000-10000"},
		{v.Orders, 2000, 4000, "order-capacity", "remastered-4000"},
		{v.LoneSprites, 500, 1000, "lone-sprite-capacity", "remastered-1000"},
		{v.FogSprites, 0, 1000, "fog", "fixed-view-255"},
	} {
		if setting.recorded == setting.modern {
			args = append(args, "--experiment-"+setting.option+"-profile", setting.profile)
		} else if setting.recorded != setting.classic {
			return nil, fmt.Errorf("unsupported recorded %s setting %d", setting.option, setting.recorded)
		}
	}
	if v.Images != 2*v.Sprites {
		return nil, fmt.Errorf("unsupported recorded sprite/image capacities %d/%d", v.Sprites, v.Images)
	}
	return args, nil
}

type browserPlan struct {
	width, height int
	starts        []map[string]int
	players       []map[string]any
	specs         []string
	webSlots      []uint32
	profile       string
	capacities    []string
}

func prepareBrowser(r *rep.Replay, c *compatibilityMetadata) (*browserPlan, error) {
	h := r.Header
	if h.Frames < 1 || h.Engine != repcore.EngineBroodWar {
		return nil, fmt.Errorf("expected a Brood War replay with playable frames")
	}
	switch h.Type {
	case repcore.GameTypeMelee, repcore.GameTypeTvB, repcore.GameType1on1, repcore.GameTypeLadder, repcore.GameTypeFFA:
	default:
		return nil, fmt.Errorf("unsupported replay game type %s", h.Type)
	}
	if c.OneOnOne != nil {
		const standard = "0400010000000000070101020200010000010000000000320000000000000000"
		if c.OneOnOne.OuterMode != standard[:8] || c.OneOnOne.Settings != standard {
			return nil, fmt.Errorf("unsupported custom One on One victory settings")
		}
	}
	width, height, legacyTable, err := browserMap(r.MapData.Debug.Data)
	if err != nil {
		return nil, err
	}
	r.Compute()
	starts := make([]map[string]int, 0, len(r.MapData.StartLocations))
	for _, s := range r.MapData.StartLocations {
		starts = append(starts, map[string]int{"slot": int(s.SlotID), "x": int(s.X), "y": int(s.Y)})
	}
	players := []map[string]any{}
	var specs []string
	var webSlots []uint32
	for _, p := range h.Players {
		if p.Observer {
			continue
		}
		if p.SlotID >= 8 || p.Type != repcore.PlayerTypeHuman || p.Race == nil || p.Race.ID >= 3 || p.Color == nil {
			return nil, fmt.Errorf("unsupported active player in slot %d", p.SlotID)
		}
		color := p.Color.ID
		if h.Version == "-1.16" && (h.Type == repcore.GameTypeMelee || h.Type == repcore.GameType1on1) {
			if color >= 8 {
				return nil, fmt.Errorf("invalid classic color index %d", color)
			}
			color = uint32(legacyTable[color])
		}
		// Classic sprites have sixteen team ramps. Use the closest named classic
		// color for an extended display color; this affects display only.
		if color >= 16 {
			best, dist := uint32(0), 1<<30
			for i := uint32(0); i < 16; i++ {
				rgb := repcore.Colors[i].RGB
				n := 0
				for _, shift := range []int{0, 8, 16} {
					d := int((rgb>>shift)&255) - int((p.Color.RGB>>shift)&255)
					n += d * d
				}
				if n < dist {
					best, dist = i, n
				}
			}
			color = best
		}
		webSlots = append(webSlots, uint32(p.SlotID), uint32(p.ID), uint32(p.Race.ID), uint32(p.Team), color)
		specs = append(specs, fmt.Sprintf("%d:%d:%d:%d:%d", p.SlotID, p.ID, p.Race.ID, p.Team, color))
		players = append(players, map[string]any{"slot": p.SlotID, "name": p.Name, "race": p.Race.Name, "team": p.Team, "color": color, "rgb": repcore.Colors[color].RGB})
	}
	if len(players) < 2 {
		return nil, fmt.Errorf("expected at least two active players")
	}
	profile := "literal"
	if h.Version == "1.21+" {
		profile = "remastered-recorded-turns"
	}
	capacities, err := browserCapacityArgs(c)
	if err != nil {
		return nil, err
	}
	return &browserPlan{
		width: width, height: height, starts: starts, players: players,
		specs: specs, webSlots: webSlots, profile: profile, capacities: capacities,
	}, nil
}

func (plan *browserPlan) input(r *rep.Replay) ([]byte, error) {
	h := r.Header
	if h.Debug == nil || len(h.Debug.Data) < 12 {
		return nil, fmt.Errorf("replay is missing its random seed")
	}
	// The web player receives the same decoded sections, slot order and limits as the native reader.
	flags := uint32(0)
	options := []string{"unit-capacity", "projectile-capacity", "visual-capacity", "order-capacity", "lone-sprite-capacity", "fog"}
	for i := 0; i < len(plan.capacities); i += 2 {
		for bit, option := range options {
			if plan.capacities[i] == "--experiment-"+option+"-profile" {
				flags |= 1 << bit
			}
		}
	}
	modernTurns := uint32(0)
	if plan.profile == "remastered-recorded-turns" {
		modernTurns = 1
	}
	mapBytes, cmdBytes := r.MapData.Debug.Data, r.Commands.Debug.Data
	var buf bytes.Buffer
	buf.WriteString("BWV1")
	words := []uint32{uint32(h.Frames), binary.LittleEndian.Uint32(h.Debug.Data[8:12]), modernTurns, flags,
		uint32(len(plan.players)), uint32(len(mapBytes)), uint32(len(cmdBytes))}
	if err := binary.Write(&buf, binary.LittleEndian, append(words, plan.webSlots...)); err != nil {
		return nil, err
	}
	buf.Write(mapBytes)
	buf.Write(cmdBytes)
	return buf.Bytes(), nil
}
