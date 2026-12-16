# Security policy

ddl2dq reads DDL, DAG code and a rules file, and writes text files. It does not
execute the code it reads, it does not connect to databases, and it makes no
network connections.

## Report a vulnerability

Do not open a public issue for a security problem. Use
[GitHub private vulnerability reporting](https://github.com/Siyavush3/ddl2dq/security/advisories/new).
Include the input file that causes the problem, if you can.

Examples of problems we want to know about:

- An input file that makes the tool crash, hang or use very much memory.
- An input file that makes the tool write outside the output folder.
- A table or column name that ends up in the generated SQL in a way that
  changes the meaning of the query (SQL injection through DDL).

Only the latest release gets security fixes.
