// SPDX-License-Identifier: MIT
// What the dependency graph says about tables: roles, direct copies, DAG schedules.
#pragma once

#include <map>
#include <set>
#include <string>
#include <vector>

#include "data.hpp"
#include "graph.hpp"
#include "sqlcols.hpp"

namespace dq {

struct DagInfo {
    std::string id;        // dag2drawio node id, for example "dag:sales_etl"
    std::string name;      // sales_etl
    std::string schedule;  // "@daily", "0 3 * * *" or empty
    std::string file;      // "path:line"
};

struct PipelineInfo {
    // Lower case table key ("schema.table") -> source, intermediate, final or temp.
    std::map<std::string, std::string> roles;
    // Direct sources of each table (tables it is built from), by key.
    std::map<std::string, std::set<std::string>> sources;
    // DAG ids that write each table.
    std::map<std::string, std::set<std::string>> writers;
    std::map<std::string, DagInfo> dags;
    std::set<std::string> readTables, writtenTables;
    // Display names of tables as found in the graph, by key.
    std::map<std::string, std::string> names;
    // Statements of the project that write tables, with the values and joins they use
    // (only with project folders: the graph JSON has no SQL).
    std::vector<WriteQuery> writes;
    bool haveSql = false;

    bool empty() const { return roles.empty() && dags.empty(); }
    std::string role(const std::string& key) const;
    // The single table that `key` is copied from (1 to 1 link), or "".
    std::string singleSource(const std::string& key) const;
    // DAGs that write the table, with schedules.
    std::vector<const DagInfo*> writersOf(const std::string& key) const;
};

// Reads dag2drawio JSON (-f json). Returns false and sets `error` on bad input.
bool loadGraphJson(const std::string& text, PipelineInfo& out, std::string& error);

// Builds the info from dag2drawio graphs (pages), merged with what `out` already has.
void addGraphs(const std::vector<d2d::Graph>& pages, PipelineInfo& out);

// Schedule period in hours: "@daily" -> 24, "0 */6 * * *" -> 6, "0 3 * * 1" -> 168.
// Returns 0 if the schedule is empty, manual (None, @once) or not understood.
double schedulePeriodHours(const std::string& schedule);

// Schedule text from a DAG node subtitle such as "Daily load\nschedule: 0 3 * * * · 11 tasks".
std::string scheduleFromSubtitle(const std::string& subtitle);

}  // namespace dq
