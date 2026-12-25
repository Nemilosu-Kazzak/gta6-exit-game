// RBF0 documents, the binary element trees GTA VI's interface layouts are made
// of: read one into a tree, change it, write it back. Header-only, no loader
// calls and no game calls: it works with any loader (it is not part of the C
// API), in a mod's document filter (keywright/game/ui.hpp's on_document) as in
// the loader's own pause menu and phone builders, which use this same code.
//
//     keywright::rbf::Document doc;
//     std::string why;
//     if (!keywright::rbf::parse(data, size, doc, &why)) return false;   // leave the game's document alone
//     keywright::rbf::Node* row = keywright::rbf::find_named(doc.root, "PREFAB_List_Item_Settings");
//     if (row == nullptr) return false;                                 // not the layout known: unchanged
//     ...
//     return keywright::rbf::write(doc, out, &why);
//
// The format, from our own reading of the game's files (1416 layouts of
// data.rpf, build 1.0.2.1):
//   "RBF0", then FB FF 01 00 in GTA VI (the "wide" marker: u32 and float values
//   take 8 bytes), then tokens up to the root's close:
//   - a struct:  descriptor index (u8), 0x00, [name], three i16 (its shape);
//   - a value:   descriptor index (u8), type (u8), [name], the value:
//                0x10 u32 (8 bytes when wide), 0x20 true, 0x30 false,
//                0x40 float (8 bytes when wide), 0x50 three floats,
//                0x60 string (i16 length, bytes);
//   - a payload: FD FF, i32 length, bytes (an element's text, NUL ended);
//   - a close:   FF FF.
//   A descriptor (a struct's or value's name) is named the first time it is
//   used: its index is then the number of names so far, followed by an i16
//   length and the name's bytes. Later uses give the index alone.
//   A struct's shape is (0, 0, n), n its string values, in all but 1279 of
//   520978 structs (a dictionary entry's integer `key` counts too); we keep a
//   read shape as it was and compute new ones.
//   An XML-style <X value="v"/> is a value token X in its parent, not a struct;
//   a string value is an attribute of its struct (<Item type="UIText">).
//
// The writer renumbers descriptors in the order the tree uses them, so nodes
// can be added, copied and removed anywhere. An unchanged tree writes back
// byte for byte.
//
// Limits: parse refuses documents over kMostBytes and trees deeper than
// kMostDepth (the game's own layouts are under 2 MiB and a few dozen levels);
// write refuses trees deeper than kMostDepth (it recurses once per level, on
// the game's thread when it runs in a filter). Nothing here throws on a bad
// document (parse and write return false); std::bad_alloc can still come from
// the vectors, which ui.hpp's filter trampoline catches.
//
// Pointers into a tree (find_named, child, value, find_all, parent_of) point
// into a children vector: inserting into or removing from that vector (or any
// vector above it that moves it) invalidates them. Find again after a change.
//
// The game's parser, not this one, is the judge of a document: a well-formed
// tree the game does not expect can still break a screen. A filter should
// check every anchor it needs and leave the document unchanged when one is
// missing (as the loader's pause menu and phone builders do).
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace keywright::rbf {

constexpr size_t kMostDepth = 256;          // structs inside structs
constexpr size_t kMostBytes = 16u << 20;    // a document parse reads

struct Node {
    enum class Kind : uint8_t { Struct, Value, Payload };
    Kind kind = Kind::Struct;
    std::string name;            // the descriptor; empty for a payload
    uint8_t type = 0;            // a value's type byte (0x10 to 0x60)
    int16_t shape[3] = {0, 0, 0};  // a struct's
    std::vector<uint8_t> data;   // a value's bytes as stored (a string's without its length); a payload's bytes
    std::vector<Node> children;  // a struct's tokens, in stream order

    // A struct's first child struct called `child`, or nullptr.
    Node* child(std::string_view child_name) {
        for (Node& c : children)
            if (c.kind == Kind::Struct && c.name == child_name) return &c;
        return nullptr;
    }
    const Node* child(std::string_view child_name) const { return const_cast<Node*>(this)->child(child_name); }
    // A struct's first child value token called `value_name` (<Visible value="false"/>,
    // or an attribute such as type), or nullptr.
    Node* value(std::string_view value_name) {
        for (Node& c : children)
            if (c.kind == Kind::Value && c.name == value_name) return &c;
        return nullptr;
    }
    const Node* value(std::string_view value_name) const { return const_cast<Node*>(this)->value(value_name); }
    // A struct's payload as text (to its first NUL); "" without one.
    std::string text() const {
        for (const Node& c : children) {
            if (c.kind != Kind::Payload) continue;
            size_t end = 0;
            while (end < c.data.size() && c.data[end] != 0) ++end;
            return std::string(reinterpret_cast<const char*>(c.data.data()), end);
        }
        return {};
    }
    // Sets a struct's payload to `text` and a NUL, adding the payload if it has none.
    void set_text(std::string_view value_text) {
        std::vector<uint8_t> bytes(value_text.begin(), value_text.end());
        bytes.push_back(0);
        for (Node& c : children) {
            if (c.kind == Kind::Payload) {
                c.data = std::move(bytes);
                return;
            }
        }
        Node payload;
        payload.kind = Kind::Payload;
        payload.data = std::move(bytes);
        children.push_back(std::move(payload));
    }
    // A value's string ("" for other types).
    std::string string() const {
        if (kind != Kind::Value || type != 0x60) return {};
        return std::string(data.begin(), data.end());
    }
    // A value read as its type stores it, wide (8 bytes) or narrow (4): an
    // integer (0x10: 8 bytes signed, 4 bytes unsigned), a number (0x40: a
    // double, or a float), a bool (0x20 true, 0x30 false). Empty for a node of
    // another type or a value of an unexpected size.
    std::optional<int64_t> as_int() const {
        if (kind != Kind::Value || type != 0x10) return std::nullopt;
        if (data.size() == 8) {
            int64_t v = 0;
            std::memcpy(&v, data.data(), 8);
            return v;
        }
        if (data.size() == 4) {
            uint32_t v = 0;
            std::memcpy(&v, data.data(), 4);
            return static_cast<int64_t>(v);
        }
        return std::nullopt;
    }
    std::optional<double> as_double() const {
        if (kind != Kind::Value || type != 0x40) return std::nullopt;
        if (data.size() == 8) {
            double v = 0;
            std::memcpy(&v, data.data(), 8);
            return v;
        }
        if (data.size() == 4) {
            float v = 0;
            std::memcpy(&v, data.data(), 4);
            return static_cast<double>(v);
        }
        return std::nullopt;
    }
    std::optional<bool> as_bool() const {
        if (kind != Kind::Value || (type != 0x20 && type != 0x30)) return std::nullopt;
        return type == 0x20;
    }
};

struct Document {
    bool wide = false;
    Node root;
};

namespace detail {

constexpr uint8_t kMagic[4] = {'R', 'B', 'F', '0'};
constexpr uint8_t kWide[4] = {0xFB, 0xFF, 0x01, 0x00};
constexpr uint8_t kClose = 0xFF;
constexpr uint8_t kPayload = 0xFD;
constexpr size_t kMostNames = 0xFD;  // indices 0xFD and up are markers

inline bool fail(std::string* error, const char* why) {
    if (error != nullptr) *error = why;
    return false;
}

class Reader {
public:
    Reader(const uint8_t* bytes, size_t size) : p_(bytes), size_(size) {}

    bool parse(Document& doc, std::string* error) {
        if (size_ < 4 || std::memcmp(p_, kMagic, 4) != 0) return fail(error, "not an RBF0 document");
        if (size_ > kMostBytes) return fail(error, "larger than rbf::kMostBytes");
        at_ = 4;
        doc.wide = size_ >= 8 && std::memcmp(p_ + 4, kWide, 4) == 0;
        if (doc.wide) at_ = 8;
        wide_ = doc.wide;
        std::vector<Node*> open;
        bool have_root = false;
        while (at_ < size_) {
            uint8_t index = 0;
            if (!u8(index)) return fail(error, "cut short");
            if (index == kClose) {
                uint8_t second = 0;
                if (!u8(second) || second != kClose) return fail(error, "a close marker without its second byte");
                if (open.empty()) return fail(error, "a close with no struct open");
                open.pop_back();
                if (open.empty()) {
                    if (at_ != size_) return fail(error, "bytes after the root's close");
                    return true;
                }
                continue;
            }
            if (index == kPayload) {
                uint8_t second = 0;
                int32_t length = 0;
                if (!u8(second) || second != kClose) return fail(error, "a payload marker without its second byte");
                if (!i32(length) || length < 0 || static_cast<size_t>(length) > size_ - at_)
                    return fail(error, "a payload past the end");
                if (open.empty()) return fail(error, "a payload outside any struct");
                Node node;
                node.kind = Node::Kind::Payload;
                node.data.assign(p_ + at_, p_ + at_ + length);
                at_ += static_cast<size_t>(length);
                open.back()->children.push_back(std::move(node));
                continue;
            }
            uint8_t type = 0;
            if (!u8(type)) return fail(error, "cut short");
            if (index == names_.size()) {
                int16_t length = 0;
                if (!i16(length) || length < 0 || static_cast<size_t>(length) > size_ - at_)
                    return fail(error, "a name past the end");
                names_.emplace_back(reinterpret_cast<const char*>(p_ + at_), static_cast<size_t>(length));
                at_ += static_cast<size_t>(length);
            } else if (index > names_.size()) {
                return fail(error, "a name index past the names read so far");
            }
            Node node;
            node.name = names_[index];
            if (type == 0) {
                for (int16_t& s : node.shape)
                    if (!i16(s)) return fail(error, "cut short in a struct's shape");
                if (open.empty()) {
                    if (have_root) return fail(error, "a second root");
                    have_root = true;
                    doc.root = std::move(node);
                    open.push_back(&doc.root);
                } else {
                    if (open.size() >= kMostDepth) return fail(error, "structs nested deeper than rbf::kMostDepth");
                    open.back()->children.push_back(std::move(node));
                    open.push_back(&open.back()->children.back());
                }
                continue;
            }
            if (open.empty()) return fail(error, "a value outside any struct");
            node.kind = Node::Kind::Value;
            node.type = type;
            size_t length = 0;
            switch (type) {
                case 0x10:
                case 0x40: length = wide_ ? 8 : 4; break;
                case 0x20:
                case 0x30: length = 0; break;
                case 0x50: length = 12; break;
                case 0x60: {
                    int16_t n = 0;
                    if (!i16(n) || n < 0) return fail(error, "a string's length past the end");
                    length = static_cast<size_t>(n);
                    break;
                }
                default: return fail(error, "a value of an unknown type");
            }
            if (length > size_ - at_) return fail(error, "a value past the end");
            node.data.assign(p_ + at_, p_ + at_ + length);
            at_ += length;
            open.back()->children.push_back(std::move(node));
        }
        return fail(error, "the root is never closed");
    }

private:
    bool u8(uint8_t& v) {
        if (size_ - at_ < 1) return false;
        v = p_[at_++];
        return true;
    }
    bool i16(int16_t& v) {
        if (size_ - at_ < 2) return false;
        std::memcpy(&v, p_ + at_, 2);
        at_ += 2;
        return true;
    }
    bool i32(int32_t& v) {
        if (size_ - at_ < 4) return false;
        std::memcpy(&v, p_ + at_, 4);
        at_ += 4;
        return true;
    }

    const uint8_t* p_;
    size_t size_;
    size_t at_ = 0;
    bool wide_ = false;
    std::vector<std::string> names_;
};

class Writer {
public:
    explicit Writer(std::vector<uint8_t>& out) : out_(out) {}

    // 0 written, 1 too many names, 2 too deep.
    int node(const Node& n, size_t depth) {
        if (n.kind == Node::Kind::Payload) {
            out_.push_back(kPayload);
            out_.push_back(kClose);
            put(static_cast<int32_t>(n.data.size()));
            out_.insert(out_.end(), n.data.begin(), n.data.end());
            return 0;
        }
        const bool is_struct = n.kind == Node::Kind::Struct;
        if (is_struct && depth >= kMostDepth) return 2;
        if (!name(n.name, is_struct ? uint8_t{0} : n.type)) return 1;
        if (is_struct) {
            for (int16_t s : n.shape) put(s);
            for (const Node& c : n.children)
                if (int r = node(c, depth + 1); r != 0) return r;
            out_.push_back(kClose);
            out_.push_back(kClose);
            return 0;
        }
        if (n.type == 0x60) put(static_cast<int16_t>(n.data.size()));
        out_.insert(out_.end(), n.data.begin(), n.data.end());
        return 0;
    }

private:
    bool name(const std::string& text, uint8_t type) {
        auto found = indices_.find(text);
        if (found != indices_.end()) {
            out_.push_back(found->second);
            out_.push_back(type);
            return true;
        }
        if (indices_.size() >= kMostNames) return false;
        auto index = static_cast<uint8_t>(indices_.size());
        indices_.emplace(text, index);
        out_.push_back(index);
        out_.push_back(type);
        put(static_cast<int16_t>(text.size()));
        out_.insert(out_.end(), text.begin(), text.end());
        return true;
    }
    template <typename T>
    void put(T v) {
        uint8_t b[sizeof(T)];
        std::memcpy(b, &v, sizeof(T));
        out_.insert(out_.end(), b, b + sizeof(T));
    }

    std::vector<uint8_t>& out_;
    std::unordered_map<std::string, uint8_t> indices_;
};

inline Node value_of(std::string_view name, uint8_t type, const void* bytes, size_t size) {
    Node node;
    node.kind = Node::Kind::Value;
    node.name = name;
    node.type = type;
    auto* p = static_cast<const uint8_t*>(bytes);
    node.data.assign(p, p + size);
    return node;
}

inline void find_all_in(Node& root, std::string_view name, std::vector<Node*>& out, size_t depth) {
    if (root.kind != Node::Kind::Struct || depth > kMostDepth) return;
    if (const Node* n = root.child("Name"); n != nullptr && n->text() == name) out.push_back(&root);
    for (Node& c : root.children) find_all_in(c, name, out, depth + 1);
}

inline void xml_escape(std::string& out, std::string_view text, bool attribute) {
    for (char ch : text) {
        switch (ch) {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            case '"':
                if (attribute) {
                    out += "&quot;";
                    break;
                }
                [[fallthrough]];
            default: out += ch;
        }
    }
}

// A value as XML text ("" for a payload or struct).
inline std::string xml_value(const Node& v) {
    if (auto i = v.as_int()) return std::to_string(*i);
    if (auto d = v.as_double()) {
        std::string s = std::to_string(*d);
        while (s.size() > 1 && s.back() == '0' && s[s.size() - 2] != '.') s.pop_back();
        return s;
    }
    if (auto b = v.as_bool()) return *b ? "true" : "false";
    if (v.type == 0x60) return v.string();
    return {};
}

inline void to_xml_in(const Node& n, std::string& out, int indent, size_t depth) {
    const std::string pad(indent < 0 ? 0 : static_cast<size_t>(indent) * depth, ' ');
    const char* eol = indent < 0 ? "" : "\n";
    if (n.kind == Node::Kind::Payload) {
        size_t end = 0;
        while (end < n.data.size() && n.data[end] != 0) ++end;
        out += pad;
        xml_escape(out, std::string_view(reinterpret_cast<const char*>(n.data.data()), end), false);
        out += eol;
        return;
    }
    if (n.kind == Node::Kind::Value) {
        out += pad + "<" + n.name;
        if (n.type == 0x50 && n.data.size() >= 12) {
            float f[3];
            std::memcpy(f, n.data.data(), 12);
            out += " x=\"" + std::to_string(f[0]) + "\" y=\"" + std::to_string(f[1]) + "\" z=\"" +
                   std::to_string(f[2]) + "\"";
        } else {
            out += " value=\"";
            xml_escape(out, xml_value(n), true);
            out += "\"";
        }
        out += "/>";
        out += eol;
        return;
    }
    out += pad + "<" + n.name;
    // Attributes: its string values and a dictionary entry's key.
    for (const Node& c : n.children) {
        if (c.kind != Node::Kind::Value || (c.type != 0x60 && c.name != "key")) continue;
        out += " " + c.name + "=\"";
        xml_escape(out, xml_value(c), true);
        out += "\"";
    }
    bool body = false;
    for (const Node& c : n.children)
        if (c.kind != Node::Kind::Value || (c.type != 0x60 && c.name != "key")) body = true;
    if (!body) {
        out += "/>";
        out += eol;
        return;
    }
    if (depth >= kMostDepth) {
        out += ">...</" + n.name + ">";
        out += eol;
        return;
    }
    // An element with only its text: <Name>X</Name> on one line.
    if (n.children.size() == 1 && n.children[0].kind == Node::Kind::Payload) {
        out += ">";
        xml_escape(out, n.text(), false);
        out += "</" + n.name + ">";
        out += eol;
        return;
    }
    out += ">";
    out += eol;
    for (const Node& c : n.children) {
        if (c.kind == Node::Kind::Value && (c.type == 0x60 || c.name == "key")) continue;
        to_xml_in(c, out, indent, depth + 1);
    }
    out += pad + "</" + n.name + ">";
    out += eol;
}

}  // namespace detail

// Reads `size` bytes. On failure returns false and says why in `error`.
inline bool parse(const uint8_t* bytes, size_t size, Document& out, std::string* error) {
    out = Document{};
    if (bytes == nullptr) return detail::fail(error, "no bytes");
    if (!detail::Reader(bytes, size).parse(out, error)) {
        out = Document{};
        return false;
    }
    return true;
}

// Writes the document. Returns false (and says why) when it uses more names
// than an index can hold (0xFD and up are markers) or nests structs deeper
// than kMostDepth.
inline bool write(const Document& doc, std::vector<uint8_t>& out, std::string* error) {
    out.clear();
    out.insert(out.end(), detail::kMagic, detail::kMagic + 4);
    if (doc.wide) out.insert(out.end(), detail::kWide, detail::kWide + 4);
    const int r = detail::Writer(out).node(doc.root, 0);
    if (r != 0) {
        out.clear();
        return detail::fail(error, r == 1 ? "more names than an index can hold"
                                          : "structs nested deeper than rbf::kMostDepth");
    }
    return true;
}

// The shape the game's files give a struct: (0, 0, its attributes), which are
// its string values and its `key` (a dictionary entry's).
inline void compute_shape(Node& node) {
    int16_t attributes = 0;
    for (const Node& c : node.children)
        if (c.kind == Node::Kind::Value && (c.type == 0x60 || c.name == "key")) ++attributes;
    node.shape[0] = 0;
    node.shape[1] = 0;
    node.shape[2] = attributes;
}

// A struct called `name` holding a payload of `text`: an element such as
// <Name>PREFAB_List_Item_Mods</Name>.
inline Node element(std::string_view name, std::string_view text) {
    Node node;
    node.name = name;
    node.set_text(text);
    compute_shape(node);
    return node;
}

// The first struct in `root` (itself included, depth first) with a child
// element <Name> whose text is `name`, or nullptr.
inline Node* find_named(Node& root, std::string_view name) {
    if (root.kind != Node::Kind::Struct) return nullptr;
    if (const Node* n = root.child("Name"); n != nullptr && n->text() == name) return &root;
    for (Node& c : root.children)
        if (Node* found = find_named(c, name)) return found;
    return nullptr;
}

// Every such struct, depth first (a struct inside another found one too).
inline std::vector<Node*> find_all(Node& root, std::string_view name) {
    std::vector<Node*> out;
    detail::find_all_in(root, name, out, 0);
    return out;
}

// Values as GTA VI's wide documents store them, e.g. <Min value="0.0"/> is
// value_double("Min", 0.0) in its parent.
inline Node value_int(std::string_view name, int64_t v) { return detail::value_of(name, 0x10, &v, sizeof(v)); }
inline Node value_double(std::string_view name, double v) { return detail::value_of(name, 0x40, &v, sizeof(v)); }
inline Node value_bool(std::string_view name, bool v) { return detail::value_of(name, v ? 0x20 : 0x30, nullptr, 0); }
inline Node value_string(std::string_view name, std::string_view v) {
    return detail::value_of(name, 0x60, v.data(), v.size());
}

// A struct called `name` with the given children, its shape computed.
inline Node make(std::string_view name, std::vector<Node> children) {
    Node node;
    node.name = name;
    node.children = std::move(children);
    compute_shape(node);
    return node;
}
// The same with a type attribute first: <Item type="UIText">...</Item>.
inline Node make_typed(std::string_view name, std::string_view type, std::vector<Node> children) {
    children.insert(children.begin(), value_string("type", type));
    return make(name, std::move(children));
}

// The struct in `root` (itself included) whose children hold `child`, or nullptr.
inline Node* parent_of(Node& root, const Node* child) {
    for (Node& c : root.children) {
        if (&c == child) return &root;
        if (c.kind == Node::Kind::Struct)
            if (Node* found = parent_of(c, child)) return found;
    }
    return nullptr;
}

// Puts `node` into `parent` right after its child `sibling`; the new node, or
// nullptr (nothing changed) when `sibling` is not one of its children. Other
// pointers into parent's children are invalid afterwards.
inline Node* insert_after(Node& parent, const Node* sibling, Node node) {
    if (sibling == nullptr || parent.children.empty() || sibling < parent.children.data() ||
        sibling >= parent.children.data() + parent.children.size())
        return nullptr;
    const auto at = static_cast<std::ptrdiff_t>(sibling - parent.children.data()) + 1;
    return &*parent.children.insert(parent.children.begin() + at, std::move(node));
}

// Takes `node` out of the tree under `root` (not root itself): false when it
// is not in it. Pointers into its parent's children are invalid afterwards.
inline bool remove(Node& root, const Node* node) {
    Node* parent = parent_of(root, node);
    if (parent == nullptr) return false;
    parent->children.erase(parent->children.begin() + (node - parent->children.data()));
    return true;
}

// The tree under `node` as XML text, for a mod's log: string values and a
// dictionary entry's key as attributes, other values as <X value="v"/> (three
// floats as x, y and z), payloads as text. `indent` spaces per level (-1: one
// line). Deeper than kMostDepth is written "...".
inline std::string to_xml(const Node& node, int indent = 2) {
    std::string out;
    detail::to_xml_in(node, out, indent, 0);
    return out;
}

}  // namespace keywright::rbf
