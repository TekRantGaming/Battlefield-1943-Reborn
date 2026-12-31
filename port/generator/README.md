# From default.xex to C++

The game's own program is code for the console's processor. This folder translates it to C++, which our runtime then runs
on a PC. Every builder makes these files once, from their own copy of the game:

```
python -I port/generator/generate.py --take
```

It opens `local/pkg/default.xex`, translates the 48,614 functions, checks the result, and puts the 328 files where
`port/runtime/build/runtime_build.py` reads them: `local/recomp/generated-0.4.8.12`. That takes a minute or two. The
files are game code. They never belong in this repository.

The last line must begin with `frozen`. It says that the files are, byte for byte, the ones our runtime and our tests were
made with (`port/runtime/build/frozen.py` has their digest). Any other answer means another version of the game, or a
change in this folder that changes the C++.

## The parts

| File | What it does |
|---|---|
| `generate.py` | Runs the steps and writes the files |
| `image.cpp` | Opens `default.xex`, which is packed and encrypted. It is a small program around our own loader (`port/loader`), which checks every page of the game's program against the file's own hashes |
| `functions.py` | Finds the code of each function: it follows the branches and the tables of jumps from the entry |
| `ppc.py` | Knows the processor's instructions: which one a word is, and its operands |
| `instructions.txt` | The C++ of each instruction. Its head says how to read it |
| `translate.py` | Writes a function: its registers, labels, calls and jumps, and the lines from `instructions.txt` |
| `usage.py` | Works out which arguments each function reads. Our runtime asks this when code of the PC calls the game |
| `facts.txt` | What the program does not say by itself, by address: where the code lies, which functions share registers with their callers, which loads reach the graphics chip |
| `header.txt`, `init.txt` | The fixed text of two of the files |

The addresses of the functions come from `functions.csv` at the top of the repository.

## Where it comes from

Until 23 December 2026 these files came from the code generator of ReXGlue's SDK 0.12, which every builder had to build
first. This is our own program, but it must write the same text: our runtime, the tests and all the numbers we measured
belong to that text. So the C++ of the instructions and the rules for registers follow ReXGlue's generator. It stands
under the BSD 3 Clause licence, and its notice is in `LICENSE-ReXGlue`.

It is made for this one game. It knows only the instructions that Battlefield 1943 uses.
