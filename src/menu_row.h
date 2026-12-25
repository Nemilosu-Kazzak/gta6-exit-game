// Puts an "Exit Game" row in the game's pause menu layout (pause_menu_main, an RBF0 document), right after Settings.
//
// The row is a copy of Settings with a name, a text and an action of its own. The name matters: ViceHook's pauseRowAdd
// keeps Settings' name and action, and such a row lit up together with Settings and opened it (seen 2026-12-25).
// Pressing ours makes the game post a menu event with our name, and nothing else.
//
// Method and RBF0 reader: mod-sdk by the keywright authors (MIT, third_party/keywright/LICENSE).
#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>
#include "keywright/rbf.hpp"

namespace menurow {
using keywright::rbf::Node;

constexpr char kScreen[] = "SCRN_PauseMenu";                 // only the pause menu's own layout has it
constexpr char kSettingsRow[] = "PREFAB_List_Item_Settings";
constexpr char kOurRow[] = "PREFAB_List_Item_ExitGameMod";
constexpr char kEventChannel[] = "PAUSE_MENU";
constexpr char kEventName[] = "EXITGAMEMOD_PRESSED";

// The game's hash of a name: one-at-a-time, in lower case
constexpr uint32_t hashOf(std::string_view name) {
    uint32_t h = 0;
    for (const char c : name) {
        h += static_cast<uint8_t>(c >= 'A' && c <= 'Z' ? c + 32 : c);
        h += h << 10;
        h ^= h >> 6;
    }
    h += h << 3;
    h ^= h >> 11;
    return h + (h << 15);
}
constexpr uint32_t kChannelHash = hashOf(kEventChannel), kEventHash = hashOf(kEventName);
constexpr uint32_t kItemSelected = 0xB841988C;  // the event's kind for a press. Focus gained and lost have others
static_assert(kChannelHash == 0x01C46AD2, "the channel the game uses for the pause menu");

inline bool isOurPress(uint32_t channel, const uint32_t* payload) {
    return channel == kChannelHash && payload && payload[0] == kItemSelected && payload[2] == kEventHash;
}

// Settings' name can also be inside paths of its own row: those have to point at our row
inline void rename(Node& node, std::string_view from, std::string_view to) {
    if (node.kind == Node::Kind::Payload || (node.kind == Node::Kind::Value && node.type == 0x60)) {
        const auto end = [&](auto at) { return std::search(at, node.data.end(), from.begin(), from.end()); };
        for (auto at = end(node.data.begin()); at != node.data.end();) {
            const auto start = at - node.data.begin();
            at = node.data.erase(at, at + static_cast<std::ptrdiff_t>(from.size()));
            node.data.insert(at, to.begin(), to.end());
            at = end(node.data.begin() + start + static_cast<std::ptrdiff_t>(to.size()));
        }
    }
    for (Node& child : node.children) rename(child, from, to);
}

// The row's pictures by name: Settings' become the game's exit door, plain and highlighted. The names were worked out from
// the hashes in VISE 0.9.10 (game_ui.cpp, pause_icon_textures): all seven icons of the list fit "index_<name>[_focus]".
constexpr struct {
    std::string_view from, to;
} kPictures[] = {{"index_settings", "index_quit"}, {"index_settings_focus", "index_quit_focus"}};
static_assert(hashOf(kPictures[0].from) == 0xEEEF2841 && hashOf(kPictures[1].from) == 0xB832F9A3);
static_assert(hashOf(kPictures[0].to) == 0x0BC80642 && hashOf(kPictures[1].to) == 0xBD1D2485);

// How many were changed. With none found the row keeps Settings' icon, which does no harm.
inline int changePictures(Node& node) {
    int changed = 0;
    if (node.kind == Node::Kind::Payload || (node.kind == Node::Kind::Value && node.type == 0x60)) {
        const auto end = std::find(node.data.begin(), node.data.end(), uint8_t{0});
        const std::string text(node.data.begin(), end);
        for (const auto& p : kPictures)
            if (text.size() == p.from.size() && hashOf(text) == hashOf(p.from)) {
                node.data.insert(node.data.erase(node.data.begin(), end), p.to.begin(), p.to.end());
                changed++;
                break;
            }
    }
    for (Node& child : node.children) changed += changePictures(child);
    return changed;
}

// OUT gets the layout with the row. False, with the reason in WHY, when anything is not as known: the game then gets its
// own layout, untouched. NOTE says what the row held before, for the log.
inline bool addRow(const uint8_t* data, size_t size, std::string_view label, std::vector<uint8_t>& out, std::string& why,
                   std::string& note) {
    namespace rbf = keywright::rbf;
    out.clear();
    rbf::Document doc;
    if (!rbf::parse(data, size, doc, &why)) return false;
    const auto no = [&](const char* reason) { return why = reason, false; };
    if (!doc.wide) return no("not GTA VI's form of a layout");
    if (!rbf::find_named(doc.root, kScreen)) return no("no pause menu screen in it");
    if (rbf::find_named(doc.root, kOurRow)) return no("the row is already there");
    Node* settings = rbf::find_named(doc.root, kSettingsRow);
    Node* list = settings ? rbf::parent_of(doc.root, settings) : nullptr;
    if (!list) return no("no Settings row");

    Node row = *settings;
    rename(row, kSettingsRow, kOurRow);
    Node* text = rbf::find_named(row, "TXT_Label");
    Node* words = text ? text->child("Text") : nullptr;
    if (text && !words) words = text->child("RawText");
    if (!words) return no("the Settings row has no label");
    words->name = "RawText";  // words as they are, not the name of one of the game's texts
    words->set_text(label);
    Node* press = rbf::find_named(row, "selectable");
    if (!press) return no("the Settings row can't be pressed");
    note = "Settings' press held:";
    for (const Node& c : press->children)
        if (c.kind == Node::Kind::Struct) note += " " + c.name;
    auto& parts = press->children;
    parts.erase(std::remove_if(parts.begin(), parts.end(),
                               [](const Node& c) {
                                   return c.kind == Node::Kind::Struct &&
                                          (c.name == "FlowOp" || c.name == "SubscreenLink" || c.name == "ScriptEventOp");
                               }),
                parts.end());
    parts.push_back(rbf::make("ScriptEventOp", {rbf::element("EventChannel", kEventChannel),
                                                rbf::element("HashParameter", kEventName)}));
    note += "; exit pictures: " + std::to_string(changePictures(row));
    if (!rbf::insert_after(*list, settings, std::move(row))) return no("the row could not be put in the list");
    return rbf::write(doc, out, &why);
}
}  // namespace menurow
