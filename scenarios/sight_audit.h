#pragma once
#define FABLE_SCOUT_AUDIT 1
#include <unordered_map>
#include <vector>
namespace sight_audit {
inline int terran;
inline unsigned scout[2]{}, source=0;
inline int first[3]={-1,-1,-1};
inline int first_mismatch=-1;
inline std::vector<unsigned char> tiles;
// Optional single-writer identity for the corrected trial. Zero denotes no writes,
// ~0u multiple possible writers and ~1u a reveal not caused by an individual unit.
inline bool record_identity = false;
inline std::vector<unsigned> writer_tags;
inline std::unordered_map<const void*, unsigned> sprite_writer;
inline unsigned merge(unsigned a, unsigned b) { return !a ? b : !b || a==b ? a : ~0u; }
inline unsigned writer(size_t i) { return i<writer_tags.size() ? writer_tags[i] : 0; }
inline std::unordered_map<const void*,unsigned char> contributors;
inline void reveal(size_t index, int recipients) {
    if (!(recipients & (1 << terran))) return;
    if (index>=tiles.size()) tiles.resize(index+1);
    const auto bit=source && source==scout[0] ? 1 : (source && source==scout[1] ? 2 : 4);
    tiles[index] |= bit;
    if (record_identity) {
        if (index>=writer_tags.size()) writer_tags.resize(index+1);
        writer_tags[index]=merge(writer_tags[index],source ? source : ~1u);
    }
}
inline unsigned at(size_t index) {
    return index<tiles.size()?tiles[index]:0;
}
}
