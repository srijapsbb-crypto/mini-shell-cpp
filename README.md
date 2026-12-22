# Mini Shell in C++

A small Unix/Linux shell demonstrating process creation, built-in commands,
redirection, and pipelines. It intentionally does not implement quotes,
variable expansion, job control, or tab completion.

## Build and run

```sh
g++ -std=c++17 -Wall -Wextra -pedantic mini_shell.cpp -o mini-shell
./mini-shell
```

Examples:

```text
mini-shell$ ls -l
mini-shell$ cd /tmp
mini-shell$ ls > files.txt
mini-shell$ cat < files.txt
mini-shell$ echo another line >> files.txt
mini-shell$ ls | grep cpp | wc -l
mini-shell$ exit
```

`cd` and `exit` are built into the shell. Commands are split on whitespace;
quotes and shell expansions are not supported.
