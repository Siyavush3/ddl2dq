// SPDX-License-Identifier: MIT
#pragma once

#include <functional>
#include <string>
#include <vector>

namespace d2d {

struct PyTask {
    std::string id;     // id inside the DAG, with task group prefix ("group.task")
    std::string label;  // task_id
    std::string op;     // operator class or decorator (@task.bash)
    std::string group;  // id of the task group, empty for top level
    std::string variant;
    bool mapped = false;
    int line = 0;
    std::string doc;
    std::vector<std::string> sqlTexts;  // inline SQL from sql=/query= arguments
    std::vector<std::string> sqlFiles;  // *.sql templates from sql=/query= arguments
    std::vector<std::string> inlets, outlets;
    std::string externalDag, externalTask, triggerDag;
    // Found inside the task's Python code (python_callable, @task body and the functions it calls):
    std::vector<std::string> reads, writes;  // data outside SQL tables: "kafka:topic", "kafka", "s3", "s3://..."
    std::vector<std::string> usedFiles;      // files the code reads, e.g. a .sql template opened with open()
    std::vector<std::string> codeSql;        // SQL passed to calls in that code (cursor.execute(...) and so on)
};

struct PyGroup {
    std::string id;
    std::string label;
    std::string parent;
    int line = 0;
};

struct PyDag {
    std::string id;
    std::string kind;  // Airflow DAG, Prefect flow, Dagster job, Dagster assets ...
    int line = 0;
    std::string schedule;
    std::string description;
    std::vector<std::string> tags;
    std::vector<std::string> scheduleDatasets;
    std::vector<std::string> templateSearchPath;
    std::vector<PyTask> tasks;
    std::vector<PyGroup> groups;
    bool synthetic = false;  // tasks found outside any DAG
};

struct PyRef {
    int dag = -1;
    std::string id;
    bool operator==(const PyRef& o) const { return dag == o.dag && id == o.id; }
    bool operator<(const PyRef& o) const { return dag != o.dag ? dag < o.dag : id < o.id; }
};

struct PyDep {
    PyRef from, to;
};

struct PyAnalysis {
    std::vector<PyDag> dags;
    std::vector<PyDep> deps;
    // Dagster-style assets that depend on other assets by name: (asset, upstream name).
    std::vector<std::pair<PyRef, std::string>> assetDeps;
    int parseErrors = 0;
};

struct PyOptions {
    // Path of the file, used for __file__ (for example "dags/sql/" + basename(__file__)).
    std::string path;
    // Reads a file the code opens (open(path).read(), Path(path).read_text()).
    // Returns false if the file is not available. May be empty.
    std::function<bool(const std::string& path, std::string& text)> readFile;
};

// Finds DAGs, tasks and their dependencies in Python source code.
// Supports Airflow (classic operators, TaskFlow API, task groups, dynamic mapping,
// chain/cross_downstream, datasets), Prefect flows and Dagster jobs/assets.
// The functions a task runs are followed too: SQL passed to any call becomes the
// task's SQL, and Kafka topics and S3 become the task's reads and writes.
// The code is never executed: it is parsed and evaluated symbolically.
PyAnalysis analyzePython(const std::string& source, const std::string& fileStem, const PyOptions& options = {});

// Cheap check if a Python file is worth parsing.
bool looksLikePipelineCode(const std::string& source);

}  // namespace d2d
