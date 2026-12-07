// SPDX-License-Identifier: GPL-2.0-or-later
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace {

enum class Type : uint32_t {
    Null,
    Boolean,
    Integer,
    UInteger,
    Real,
    String,
    Array,
    Object,
};

struct Node;
using Elements = std::vector<std::unique_ptr<Node>>;
using Members = std::map<std::string, std::unique_ptr<Node>>;

struct Value {
    Node* node;
    uint64_t unused[3];
};
static_assert(sizeof(Value) == 0x20, "sce::Json::Value size");

struct String {
    std::string* text;
};

struct Array {
    Elements* elements;
};

struct Object {
    Members* members;
};

struct Node {
    Type type = Type::Null;
    bool boolean = false;
    uint64_t integer = 0;
    double real = 0.0;
    std::string string;
    Elements elements;
    Members members;
    Value guest{this, {}};

    Node() = default;
    Node(const Node&) = delete;
    Node& operator=(const Node&) = delete;
};

void Assign(Node& to, const Node& from);

std::unique_ptr<Node> Copy(const Node& from) {
    auto node = std::make_unique<Node>();
    Assign(*node, from);
    return node;
}

Elements Copy(const Elements& from) {
    Elements elements;
    elements.reserve(from.size());
    for (const auto& element : from) {
        elements.push_back(Copy(*element));
    }
    return elements;
}

Members Copy(const Members& from) {
    Members members;
    for (const auto& [key, member] : from) {
        members.emplace(key, Copy(*member));
    }
    return members;
}

void Assign(Node& to, const Node& from) {
    std::string string = from.string;
    Elements elements = Copy(from.elements);
    Members members = Copy(from.members);
    to.type = from.type;
    to.boolean = from.boolean;
    to.integer = from.integer;
    to.real = from.real;
    to.string = std::move(string);
    to.elements = std::move(elements);
    to.members = std::move(members);
}

void WriteString(std::string& out, const std::string& string) {
    out += '"';
    for (const char c : string) {
        const uint8_t byte = static_cast<uint8_t>(c);
        switch (byte) {
        case '\b':
            out += "\\b";
            break;
        case '\t':
            out += "\\t";
            break;
        case '\n':
            out += "\\n";
            break;
        case '\f':
            out += "\\f";
            break;
        case '\r':
            out += "\\r";
            break;
        case '"':
            out += "\\\"";
            break;
        case '/':
            out += "\\/";
            break;
        case '\\':
            out += "\\\\";
            break;
        default:
            if (byte < 0x20 || byte == 0x7f) {
                char esc[8];
                std::snprintf(esc, sizeof(esc), "\\u%04x", static_cast<unsigned>(byte));
                out += esc;
            } else {
                out += c;
            }
            break;
        }
    }
    out += '"';
}

void WriteReal(std::string& out, double real) {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.6f", real);
    std::string text(buf);
    const size_t point = text.find('.');
    if (point != std::string::npos && text.find_first_not_of('0', point + 1) == std::string::npos) {
        text.resize(point);
    }
    out += text;
}

void Write(std::string& out, const Node& node) {
    switch (node.type) {
    case Type::Null:
        out += "null";
        break;
    case Type::Boolean:
        out += node.boolean ? "true" : "false";
        break;
    case Type::Integer:
        out += std::to_string(static_cast<int64_t>(node.integer));
        break;
    case Type::UInteger:
        out += std::to_string(node.integer);
        break;
    case Type::Real:
        WriteReal(out, node.real);
        break;
    case Type::String:
        WriteString(out, node.string);
        break;
    case Type::Array: {
        out += '[';
        bool first = true;
        for (const auto& element : node.elements) {
            if (!first) {
                out += ',';
            }
            first = false;
            Write(out, *element);
        }
        out += ']';
        break;
    }
    case Type::Object: {
        out += '{';
        bool first = true;
        for (const auto& [key, member] : node.members) {
            if (!first) {
                out += ',';
            }
            first = false;
            WriteString(out, key);
            out += ':';
            Write(out, *member);
        }
        out += '}';
        break;
    }
    }
}

Node* NewNode(Type type) {
    auto* node = new Node;
    node->type = type;
    return node;
}

Value* ValueConstruct(Value* self) {
    if (self) {
        self->node = NewNode(Type::Null);
    }
    return self;
}

Value* ValueConstructInteger(Value* self, int64_t integer) {
    if (self) {
        self->node = NewNode(Type::Integer);
        self->node->integer = static_cast<uint64_t>(integer);
    }
    return self;
}

Value* ValueConstructUInteger(Value* self, uint64_t integer) {
    if (self) {
        self->node = NewNode(Type::UInteger);
        self->node->integer = integer;
    }
    return self;
}

Value* ValueConstructReal(Value* self, double real) {
    if (self) {
        self->node = NewNode(Type::Real);
        self->node->real = real;
    }
    return self;
}

Value* ValueConstructString(Value* self, const String* string) {
    if (self) {
        self->node = NewNode(Type::String);
        if (string && string->text) {
            self->node->string = *string->text;
        }
    }
    return self;
}

Value* ValueConstructArray(Value* self, const Array* array) {
    if (self) {
        self->node = NewNode(Type::Array);
        if (array && array->elements) {
            self->node->elements = Copy(*array->elements);
        }
    }
    return self;
}

Value* ValueConstructObject(Value* self, const Object* object) {
    if (self) {
        self->node = NewNode(Type::Object);
        if (object && object->members) {
            self->node->members = Copy(*object->members);
        }
    }
    return self;
}

void ValueDestruct(Value* self) {
    if (self) {
        delete self->node;
        self->node = nullptr;
    }
}

Value* ValueAssign(Value* self, const Value* other) {
    if (self && self->node && other && other->node) {
        Assign(*self->node, *other->node);
    }
    return self;
}

void ValueSet(Value* self, const Value* other) {
    if (self && self->node && other && other->node) {
        Assign(*self->node, *other->node);
    }
}

void ValueClear(Value* self) {
    if (self && self->node) {
        Assign(*self->node, Node{});
    }
}

int32_t ValueSerialize(Value* self, String* out) {
    if (!self || !self->node || !out || !out->text) {
        return static_cast<int32_t>(0x80920102u);
    }
    Write(*out->text, *self->node);
    return 0;
}

String* StringConstruct(String* self) {
    if (self) {
        self->text = new std::string;
    }
    return self;
}

String* StringConstructChars(String* self, const char* chars) {
    if (self) {
        self->text = new std::string(chars ? chars : "");
    }
    return self;
}

void StringDestruct(String* self) {
    if (self) {
        delete self->text;
        self->text = nullptr;
    }
}

const char* StringCStr(const String* self) {
    return (self && self->text) ? self->text->c_str() : "";
}

Array* ArrayConstruct(Array* self) {
    if (self) {
        self->elements = new Elements;
    }
    return self;
}

void ArrayDestruct(Array* self) {
    if (self) {
        delete self->elements;
        self->elements = nullptr;
    }
}

void ArrayPushBack(Array* self, const Value* value) {
    if (self && self->elements && value && value->node) {
        self->elements->push_back(Copy(*value->node));
    }
}

uint64_t ArraySize(const Array* self) {
    return (self && self->elements) ? self->elements->size() : 0;
}

Object* ObjectConstruct(Object* self) {
    if (self) {
        self->members = new Members;
    }
    return self;
}

Object* ObjectConstructCopy(Object* self, const Object* other) {
    if (self) {
        self->members = (other && other->members) ? new Members(Copy(*other->members)) : new Members;
    }
    return self;
}

void ObjectDestruct(Object* self) {
    if (self) {
        delete self->members;
        self->members = nullptr;
    }
}

Object* ObjectAssign(Object* self, const Object* other) {
    if (self && self->members && other && other->members) {
        Members members = Copy(*other->members);
        *self->members = std::move(members);
    }
    return self;
}

Value* ObjectSubscript(Object* self, const String* key) {
    if (!self || !self->members) {
        return nullptr;
    }
    const std::string name = (key && key->text) ? *key->text : std::string{};
    auto& member = (*self->members)[name];
    if (!member) {
        member = std::make_unique<Node>();
    }
    return &member->guest;
}

void* InitializerConstruct(void* self) {
    return self;
}

void InitializerDestruct(void* self) {
    (void)self;
}

int32_t InitializerInitialize(void* self, const void* parameter) {
    (void)self;
    (void)parameter;
    return 0;
}

int32_t InitializerTerminate(void* self) {
    (void)self;
    return 0;
}

void* MemAllocatorConstruct(void* self) {
    return self;
}

void MemAllocatorDestruct(void* self) {
    (void)self;
}

void MemAllocatorNotifyError(void* self, int32_t error, uint64_t size, void* user_data) {
    (void)self;
    (void)error;
    (void)size;
    (void)user_data;
}

} // namespace

extern "C" uintptr_t gr2_json2_import(const char* library, const char* nid) {
    if (!library || !nid ||
        (std::strcmp(library, "libSceJson2") != 0 && std::strcmp(library, "libSceJson") != 0)) {
        return 0;
    }
    static const struct {
        const char* nid;
        uintptr_t address;
    } bindings[] = {
        {"qBMjqyBn3OM", reinterpret_cast<uintptr_t>(ValueConstruct)},
        {"0lLK8+kDqmE", reinterpret_cast<uintptr_t>(ValueConstructInteger)},
        {"x4AUdbhpRB0", reinterpret_cast<uintptr_t>(ValueConstructUInteger)},
        {"sOmU4vnx3s0", reinterpret_cast<uintptr_t>(ValueConstructReal)},
        {"sZIoMRGO+jk", reinterpret_cast<uintptr_t>(ValueConstructString)},
        {"iZeYfOxtMRg", reinterpret_cast<uintptr_t>(ValueConstructArray)},
        {"3xUXnmUkXfo", reinterpret_cast<uintptr_t>(ValueConstructObject)},
        {"WTtYf+cNnXI", reinterpret_cast<uintptr_t>(ValueDestruct)},
        {"4zrm6VrgIAw", reinterpret_cast<uintptr_t>(ValueAssign)},
        {"XL8+BUqjB1w", reinterpret_cast<uintptr_t>(ValueSet)},
        {"FIjXN2TkuTs", reinterpret_cast<uintptr_t>(ValueClear)},
        {"R7FDWtcN6f8", reinterpret_cast<uintptr_t>(ValueSerialize)},
        {"qSmqLXXCPas", reinterpret_cast<uintptr_t>(StringConstruct)},
        {"9KUZFjI1IxA", reinterpret_cast<uintptr_t>(StringConstructChars)},
        {"cG1VE2HMl6c", reinterpret_cast<uintptr_t>(StringDestruct)},
        {"L1KAkYWml-M", reinterpret_cast<uintptr_t>(StringCStr)},
        {"JP-PtKMiI1E", reinterpret_cast<uintptr_t>(ArrayConstruct)},
        {"HJ8GpRT1aiw", reinterpret_cast<uintptr_t>(ArrayDestruct)},
        {"zQtLRTqceMY", reinterpret_cast<uintptr_t>(ArrayPushBack)},
        {"rQGJeNjOuUk", reinterpret_cast<uintptr_t>(ArraySize)},
        {"OJPTonqdg0I", reinterpret_cast<uintptr_t>(ObjectConstruct)},
        {"a+W7HHlwpBs", reinterpret_cast<uintptr_t>(ObjectConstructCopy)},
        {"5JmzZt8twAo", reinterpret_cast<uintptr_t>(ObjectDestruct)},
        {"urOpESTBZmo", reinterpret_cast<uintptr_t>(ObjectAssign)},
        {"ERuf9y0DY84", reinterpret_cast<uintptr_t>(ObjectSubscript)},
        {"cK6bYHf-Q5E", reinterpret_cast<uintptr_t>(InitializerConstruct)},
        {"RujUxbr3haM", reinterpret_cast<uintptr_t>(InitializerDestruct)},
        {"Cxwy7wHq4J0", reinterpret_cast<uintptr_t>(InitializerInitialize)},
        {"PR5k1penBLM", reinterpret_cast<uintptr_t>(InitializerTerminate)},
        {"-hJRce8wn1U", reinterpret_cast<uintptr_t>(MemAllocatorConstruct)},
        {"OcAgPxcq5Vk", reinterpret_cast<uintptr_t>(MemAllocatorDestruct)},
        {"i-XwZjw0OOY", reinterpret_cast<uintptr_t>(MemAllocatorNotifyError)},
    };
    for (const auto& entry : bindings) {
        if (std::strcmp(nid, entry.nid) == 0) {
            return entry.address;
        }
    }
    return 0;
}
