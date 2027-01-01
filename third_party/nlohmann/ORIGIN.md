# nlohmann/json: reading and writing JSON

`json.hpp` by Niels Lohmann (version 3.12.0, MIT licence, `LICENSE.MIT`). It is the same file RE:CUE 0.5.1
was built with.

Only the export uses it (`src/exporta_proyecto.cpp` and `src/exporta_bounce.cpp`): it reads the saved
project (XPJ) and writes the pattern and the Bounce project. With the same library, key order and number
formatting are those of 0.5.1, and what is exported comes out byte for byte the same.
