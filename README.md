# capnpc-dart

A [Cap'n Proto](https://capnproto.org/) compiler plugin that generates Dart
source from `.capnp` schema files.

```
capnp compile -o dart addressbook.capnp
```

The generated Dart code provides:

- **Reader** classes with zero-copy `ByteData` accessors for every struct field
- **Builder** classes for constructing messages (scalar fields)
- **Client** and **Server** stubs for Cap'n Proto interfaces
- **Enum** types with `fromInt()` helpers

No runtime capnp dependency is required -- the generated code only imports
`dart:typed_data` and `dart:convert`.

## Requirements

- C++23 compiler (GCC 13+ or Clang 16+)
- CMake 3.20+
- Cap'n Proto development libraries (`capnproto-devel`)
- `capnp` command-line tool (comes with `capnproto`)

## Building

```sh
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

This produces `build/capnpc-dart`.

## Installation

Copy or symlink the binary into your `PATH` as `capnpc-dart`:

```sh
sudo cp build/capnpc-dart /usr/local/bin/capnpc-dart
```

The `capnp` tool discovers plugins by name: `capnp compile -o dart` looks for
`capnpc-dart` on `PATH`.

## Usage

```sh
capnp compile -o dart schema.capnp
```

This produces `schema.capnp.dart` in the current directory.

To specify an output directory:

```sh
capnp compile -o capnpc-dart:output/dir schema.capnp
```

### CMake integration

The `CMakeLists.txt` includes a `capnp_generate_dart()` function:

```cmake
find_package(CapnProto REQUIRED)

add_executable(capnpc-dart capnpc-dart.cpp)
target_link_libraries(capnpc-dart CapnProto::capnp CapnProto::kj)

capnp_generate_dart(schemas/addressbook.capnp)
```

## Generated code example

Given this schema:

```capnp
struct Person {
  name  @0 :Text;
  email @1 :Text;
  id    @2 :Int32;
}
```

The plugin generates:

```dart
final class PersonReader extends CapnpReader {
  String get name  => _readText(0);
  String get email => _readText(1);
  int    get id    => _data.getInt32(_dataOff + 0, Endian.little);
}

final class PersonBuilder extends CapnpBuilder {
  set id(int v) => _data.setInt32(_dataOff + 0, v, Endian.little);
}
```

## Testing

The `test/` directory contains a Dart test project that verifies the generated
readers against real Cap'n Proto binary data.

```sh
# Generate test fixture (requires capnp C++ headers)
cd test
capnp compile -oc++ addressbook.capnp
g++ -std=c++23 -O2 -o gen_test_data gen_test_data.cpp addressbook.capnp.c++ \
    $(pkg-config --cflags --libs capnp-rpc)
./gen_test_data > test_addressbook.bin

# Generate Dart code
capnp compile -o ../build/capnpc-dart addressbook.capnp

# Run tests
dart pub get
dart test
```

## Supported Cap'n Proto features

| Feature | Reader | Builder |
|---------|--------|---------|
| Scalar fields (Bool, Int8..Int64, UInt8..UInt64, Float32, Float64) | Yes | Yes |
| Text | Yes | -- |
| Data | Yes | -- |
| Enum | Yes (as int) | Yes (as int) |
| Nested structs | Yes | -- |
| List\<scalar\> | Yes | -- |
| List\<Text\> | Yes | -- |
| List\<struct\> (inline composite) | Yes | -- |
| List\<Bool\> | Yes | -- |
| Unions (discriminant) | Yes (`which` getter) | -- |
| Interface (Client/Server stubs) | Stub | Stub |
| Constants | Yes (scalar + text) | N/A |
| Groups | -- | -- |
| Far pointers (multi-segment) | -- | -- |
| Default values | -- | -- |

## Security

The generated Dart readers validate all wire data before accessing it:

- Pointer tag checks (struct vs list vs invalid)
- Bounds checking on every read (`_checkBounds`)
- Negative byte count detection for Text pointers
- OOB detection in `.from()` factory constructors
- All validation uses `throw CapnpError(...)`, never `assert()`

Malformed messages produce descriptive `CapnpError` exceptions rather than
undefined behavior.

## License

Apache-2.0
