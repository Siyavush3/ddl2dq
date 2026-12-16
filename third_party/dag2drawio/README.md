# dag2drawio core (vendored)

The analysis core of [dag2drawio](https://github.com/Siyavush3/dag2drawio) 1.0.0
(commit a6cc12a), copied without changes from `src/core/`. MIT license, see `LICENSE`.

ddl2dq uses it to read Python DAGs and SQL directly (`--project`), so a separate
`dag2drawio -f json` step is not needed.

To update: copy `src/core/*.cpp` and `src/core/*.hpp` from a newer dag2drawio release
and change the version above.
