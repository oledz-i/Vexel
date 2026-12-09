#pragma once
#include "pch.h"
#include "library.h"

namespace vexel::art {

enum class Kind { Grid, Hero, Logo, Icon };

struct Candidate {
    std::string url;
    std::string thumb;
    int width = 0, height = 0;
    std::vector<uint8_t> thumb_bytes; // filled when downloaded
};

struct Match {
    int id = 0;
    std::string name;
    std::string year;
};

struct Meta {
    bool loaded = false;
    bool failed = false;
    std::string name;
    std::string summary;
    int critic = -1; // 0-100, -1 unknown
    int user = -1;
    std::string genres;
    std::string developer;
    std::string release;
    std::string source; // where it came from
};

void init();
void shutdown();

// Paths of art on disk for a game (empty until downloaded). Kick off downloads as needed.
std::wstring cover(const GamePtr &g);  // portrait box art
std::wstring hero(const GamePtr &g);   // wide banner
Meta meta(const GamePtr &g);           // description and scores

bool has_steamgriddb_key();
bool has_igdb_keys();

// Art picker (SteamGridDB)
void search(const std::string &term, std::function<void(std::vector<Match>)> done);
void candidates(int game_id, Kind kind, std::function<void(std::vector<Candidate>)> done);
void choose(const GamePtr &g, Kind kind, const Candidate &c, std::function<void(bool)> done);
void set_match(const GamePtr &g, int sgdb_id);
void refresh(const GamePtr &g); // forget cached art + meta and fetch again
void retry_all();                // after API keys change

} // namespace vexel::art
