// SPDX-License-Identifier: MIT
// Small readers for JSON and for the YAML subset used by dq-rules.yml.
#pragma once

#include <string>
#include <utility>
#include <vector>

namespace dq {

// A parsed JSON or YAML value. YAML scalars are kept as strings.
struct Value {
    enum Type { Null, Bool, Number, String, List, Map };
    Type type = Null;
    bool boolean = false;
    double number = 0;
    std::string text;                                 // String (also the source text of YAML scalars)
    std::vector<Value> items;                         // List
    std::vector<std::pair<std::string, Value>> keys;  // Map, in file order
    int line = 0;                                     // YAML: line of the value

    bool isNull() const { return type == Null; }
    bool isMap() const { return type == Map; }
    bool isList() const { return type == List; }
    bool isScalar() const { return type == String || type == Number || type == Bool; }

    // Map lookup, nullptr if absent or not a map.
    const Value* get(const std::string& key) const;
    // Scalar as text ("" for null, lists and maps).
    std::string str() const;
    std::string str(const std::string& key) const;
    // Scalar as a number. Returns false if it is not a number.
    bool toNumber(double& out) const;
    // Scalar as a boolean (true/false/yes/no/on/off/1/0).
    bool toBool(bool& out) const;
    // A scalar or a list of scalars as a list of strings.
    std::vector<std::string> strings() const;
};

// Parses JSON. Returns false and sets `error` (with line) on bad input.
bool parseJson(const std::string& text, Value& out, std::string& error);

// Parses the YAML used by config files: block maps and lists, flow lists [a, b]
// and maps {a: 1}, plain, single and double quoted scalars, comments, `|` and `>`
// blocks. Anchors, tags and multiple documents are not supported.
bool parseYaml(const std::string& text, Value& out, std::string& error);

}  // namespace dq
