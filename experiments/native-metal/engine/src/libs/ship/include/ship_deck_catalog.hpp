#pragma once
#include <cstddef>
#include <cstdlib>
#include <initializer_list>
#include <cstring>
#include <string_view>

namespace storm_metal {
inline bool shipDeckSurfaceEnabled() {
    static const bool value=[]{
        const auto* setting=std::getenv("STORM_METAL_DECK_SURFACE");
        return !setting || std::strcmp(setting,"0")!=0;
    }();
    return value;
}

// Reviewed stock root-GM/base-texture pairs. Shared and mixed-role atlases
// remain unclassified. The caller still needs a hull-only draw scope.
inline std::string_view shipDeckLeaf(std::string_view path) {
    const auto slash = path.find_last_of("/\\");
    return slash == std::string_view::npos ? path : path.substr(slash + 1);
}

inline bool shipDeckCaseEqual(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        const char c = a[i] >= 'A' && a[i] <= 'Z' ? char(a[i] + 'a' - 'A') : a[i];
        if (c != b[i]) return false;
    }
    return true;
}

// Walkable boarding/deck locations have their own static GM; the ship's
// hull atlas never appears in that render scope. Only real primary meshes,
// not cabins, apparatus, day/night props, cloth or arbitrary city models.
inline std::string_view locationDeckTexture(std::string_view modelPath) {
    bool inDecks=false;
    while(true) {
        auto slash=modelPath.find_first_of("/\\");
        if(slash==std::string_view::npos)break;
        if(shipDeckCaseEqual(modelPath.substr(0,slash),"decks"))inDecks=true;
        modelPath.remove_prefix(slash+1);
    }
    if(!inDecks)return {};
    if(modelPath.size()>3 && shipDeckCaseEqual(modelPath.substr(modelPath.size()-3),".gm"))modelPath.remove_suffix(3);
    for(auto name:{"decklow","deckmedium","deckbig","decklowvsmedium","decklowvsbig","deckmediumvsbig"})
        if(shipDeckCaseEqual(modelPath,name))return "deckplanksu1.tga";
    for(auto name:{"deck2","gdeck","oldeck"})
        if(shipDeckCaseEqual(modelPath,name))return "deckplanksu2.tga";
    return {};
}

inline std::string_view shipDeckTextureForModel(std::string_view modelPath) {
    if(auto deck=locationDeckTexture(modelPath); !deck.empty())return deck;
    auto model = shipDeckLeaf(modelPath);
    if (model.size() > 3 && shipDeckCaseEqual(model.substr(model.size()-3), ".gm")) model.remove_suffix(3);
    struct Deck { std::string_view model, texture; };
    static constexpr Deck decks[] = {
        {"arabellaship1", "deck.tga"},
        {"barkas1", "deck.tga"},
        {"barkentine1", "deck.tga"},
        {"barque_w1", "deck.tga"},
        {"frigate_h1", "deck_new01.tga"},
        {"barque1", "deckplankst3.tga"},
        {"battleship1", "deck.tga"},
        {"bilancetta1", "deck.tga"},
        {"brig1", "deck_brig.tga"},
        {"brig_l1", "deck.tga"},
        {"brigantine1", "deck.tga"},
        {"brigqeen1", "dek3.tga"},
        {"brigsw1", "deck.tga"},
        {"caracca1", "deck_carraca.tga"},
        {"caravel1", "deck.tga"},
        {"caravel_w1", "deck.tga"},
        {"corvette_l1", "deck.tga"},
        {"corvette_quest1", "deck.tga"},
        {"corvette_quest_o1", "deck.tga"},
        {"cutter1", "deck.tga"},
        {"eastindiaman1", "wooddeck2.tga"},
        {"enslaver1", "deckx.tga"},
        {"feluca1", "deckplanksu3.tga"},
        {"fleut1", "deck_fleut.tga"},
        {"flyingdutchman1", "deckdutchman.tga"},
        {"flyingdutchman_o1", "deckdutchman.tga"},
        {"frigate1", "deck.tga"},
        {"frigate_m1", "deck.tga"},
        {"frigatequeen1", "deck.tga"},
        {"galeon1", "deck.tga"},
        {"galeon_h1", "spgaleon_deck.tga"},
        {"galeon_l1", "deck.tga"},
        {"ketch1", "ketch_deck.tga"},
        {"lineship1", "linedeckag.tga"},
        {"lugger1", "deck.tga"},
        {"manowar1", "deck.tga"},
        {"pinnace1", "deck.tga"},
        {"polacre1", "poldeck.tga"},
        {"polacre_q1", "qdeckag.tga"},
        {"santisima1", "deck.tga"},
        {"schooner1", "deck.tga"},
        {"schooner_w1", "deck_warschoon1.tga"},
        {"shnyava1", "deck_snauw.tga"},
        {"sloop1", "deck.tga"},
        {"soleyru1", "deck.tga"},
        {"veinard1", "paluba.tga"},
        {"warship1", "deck.tga"},
        {"xebek_l1", "deck.tga"},
        {"xebekvml1", "deck.tga"},
    };
    for (const auto &deck : decks)
        if (shipDeckCaseEqual(model, deck.model)) return deck.texture;
    return {};
}

inline bool shipDeckTextureMatches(std::string_view texturePath, std::string_view expected) {
    if (expected.empty()) return false;
    auto texture = shipDeckLeaf(texturePath);
    // Storm labels the requested texture with or without its container suffix.
    if (texture.size() > 3 && shipDeckCaseEqual(texture.substr(texture.size()-3), ".tx")) texture.remove_suffix(3);
    return shipDeckCaseEqual(texture, expected);
}

}
