# Computer Networks — MIMUW

Coursework for **Sieci Komputerowe (SIK)** at the Faculty of Mathematics, Informatics and Mechanics, University of Warsaw. Each subdirectory is a self-contained assignment with its own build, tests, and write-up.

## Assignments

| # | Project | Topic | Stack | Status |
|---|---------|-------|-------|--------|
| 1 | [kayles-game](kayles-game/) | Two-player Kayles over a custom UDP application protocol — single-threaded event-driven server and CLI client | C, POSIX sockets, GNU Make | Done |

Future assignments will be added as new top-level subdirectories.

## Repository layout

```
computer-networks-mimuw/
├── README.md           ← this file
├── .gitignore
└── kayles-game/        ← assignment 1: see its README for full details
    ├── Makefile
    ├── README.md
    ├── src/
    └── tests/
```

## Building any assignment

Each project is independent. From inside its directory:

```bash
make           # build
make clean     # remove artifacts
```

See the `README.md` inside each subdirectory for assignment-specific build and run commands, design notes, and test instructions.
