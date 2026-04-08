// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 Joel Winarske
//
// capnpc-dart.cpp
//
// Cap'n Proto compiler plugin: reads CodeGeneratorRequest from stdin,
// emits a Dart source file for each requested file.

#include <capnp/schema-loader.h>
#include <capnp/schema.capnp.h>
#include <capnp/schema.h>
#include <capnp/serialize.h>
#include <kj/io.h>
#include <kj/main.h>
#include <kj/string.h>

#include <unistd.h>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
#include <string>
#include <string_view>

namespace {
// ── Utilities ─────────────────────────────────────────────────────────────

std::string toCamel(const std::string_view s) {
  std::string out;
  bool next_upper = false;
  for (const char c : s) {
    if (c == '_') {
      next_upper = true;
      continue;
    }
    out += next_upper ? static_cast<char>(std::toupper(c)) : c;
    next_upper = false;
  }
  return out;
}

std::string escapeDartString(const std::string_view s) {
  std::string out;
  for (const char c : s) {
    switch (c) {
      case '\\':
        out += "\\\\";
        break;
      case '\'':
        out += "\\'";
        break;
      case '$':
        out += "\\$";
        break;
      case '\n':
        out += "\\n";
        break;
      case '\r':
        out += "\\r";
        break;
      case '\t':
        out += "\\t";
        break;
      case '\0':
        out += "\\x00";
        break;
      default:
        out += c;
        break;
    }
  }
  return out;
}

std::string capitalise(const std::string_view s) {
  if (s.empty())
    return {};
  std::string r{s};
  r.at(0) = static_cast<char>(std::toupper(r.at(0)));
  return r;
}

// Strip "file.capnp:" prefix, remove dots for valid Dart identifiers.
std::string shortName(const capnp::Schema schema) {
  const std::string dn{schema.getProto().getDisplayName().cStr()};
  const auto colon = dn.rfind(':');
  const std::string raw =
      colon == std::string::npos ? dn : dn.substr(colon + 1);
  std::string out;
  for (const char c : raw) {
    if (c != '.')
      out += c;
  }
  return out;
}

// ── Type mapping ──────────────────────────────────────────────────────────

struct DartType {
  std::string name;
  int byteSize;
  bool isScalar;
  std::string byteDataGetter;
  std::string byteDataSetter;
};

DartType mapType(const capnp::Type t) {
  using Which = capnp::schema::Type::Which;
  switch (t.which()) {
    case Which::VOID:
      return {"void", 0, false, "", ""};
    case Which::BOOL:
      return {"bool", 1, true, "getUint8", "setUint8"};
    case Which::INT8:
      return {"int", 1, true, "getInt8", "setInt8"};
    case Which::INT16:
      return {"int", 2, true, "getInt16", "setInt16"};
    case Which::INT32:
      return {"int", 4, true, "getInt32", "setInt32"};
    case Which::INT64:
      return {"int", 8, true, "getInt64", "setInt64"};
    case Which::UINT8:
      return {"int", 1, true, "getUint8", "setUint8"};
    case Which::UINT16:
      return {"int", 2, true, "getUint16", "setUint16"};
    case Which::UINT32:
      return {"int", 4, true, "getUint32", "setUint32"};
    case Which::UINT64:
      return {"int", 8, true, "getUint64", "setUint64"};
    case Which::FLOAT32:
      return {"double", 4, true, "getFloat32", "setFloat32"};
    case Which::FLOAT64:
      return {"double", 8, true, "getFloat64", "setFloat64"};
    case Which::TEXT:
      return {"String", 0, false, "", ""};
    case Which::DATA:
      return {"Uint8List", 0, false, "", ""};
    case Which::ENUM:
      return {"int", 2, true, "getUint16", "setUint16"};
    case Which::STRUCT: {
      const std::string sName = capitalise(shortName(t.asStruct())) + "Reader";
      return {sName, 0, false, "", ""};
    }
    case Which::LIST: {
      const auto elem = mapType(t.asList().getElementType());
      return {"List<" + elem.name + ">", 0, false, "", ""};
    }
    case Which::INTERFACE: {
      const std::string iName =
          capitalise(shortName(t.asInterface())) + "Client";
      return {iName, 0, false, "", ""};
    }
    case Which::ANY_POINTER:
    default:
      return {"dynamic", 0, false, "", ""};
  }
}

// ── Offset computation ─────────────────────────────────────────────────────

struct FieldOffset {
  int section;  // 0 = data, 1 = pointer
  int byteOffset;
  int bitIndex;  // for Bool
  bool isBool;
};

FieldOffset computeOffset(const capnp::StructSchema::Field& field) {
  const auto slot = field.getProto().getSlot();
  const auto idx = slot.getOffset();
  const auto type = field.getType();
  using Which = capnp::schema::Type::Which;

  if (type.which() == Which::BOOL)
    return {0, static_cast<int>(idx / 8), static_cast<int>(idx % 8), true};
  if (type.which() == Which::VOID)
    return {0, 0, 0, false};
  if (type.which() == Which::TEXT || type.which() == Which::DATA ||
      type.which() == Which::LIST || type.which() == Which::STRUCT ||
      type.which() == Which::INTERFACE || type.which() == Which::ANY_POINTER)
    return {1, static_cast<int>(idx * 8), 0, false};
  const auto dt = mapType(type);
  return {0, static_cast<int>(idx * dt.byteSize), 0, false};
}

// ── Code generation ────────────────────────────────────────────────────────

class DartGenerator {
 public:
  explicit DartGenerator(capnp::SchemaLoader& loader) : loader_(loader) {}

  std::string generateFile(const capnp::Schema fileSchema,
                           const std::string_view filename) {
    std::ostringstream out;
    out << "// GENERATED by capnpc-dart — DO NOT EDIT\n"
        << "// Source: " << filename << "\n\n"
        << "// ignore_for_file: constant_identifier_names\n"
        << "// ignore_for_file: non_constant_identifier_names\n\n"
        << "import 'dart:typed_data';\n"
        << "import 'dart:convert' show utf8;\n\n"
        << "// ═══════════════════════════════════════════════════\n"
        << "// Cap'n Proto generated Dart — " << filename << "\n"
        << "// File ID: 0x" << std::hex << fileSchema.getProto().getId()
        << std::dec << "\n"
        << "// ═══════════════════════════════════════════════════\n\n";

    out << capnpReaderBase();

    for (auto nested : fileSchema.getProto().getNestedNodes()) {
      genNode(loader_.get(nested.getId()), out);
    }
    return out.str();
  }

 private:
  capnp::SchemaLoader& loader_;
  std::set<uint64_t>
      emittedStructIds_;  // R6: track generated structs to avoid duplicates

  static std::string capnpReaderBase() {
    return R"(
class CapnpError implements Exception {
  final String message;
  const CapnpError(this.message);
  @override
  String toString() => 'CapnpError: $message';
}

abstract base class CapnpReader {
  final ByteData _data;
  final int _dataOff;
  final int _ptrOff;
  final int _dataWords;
  final int _ptrCount;

  const CapnpReader(this._data, this._dataOff, this._ptrOff,
                    this._dataWords, this._ptrCount);

  void _checkBounds(int offset, int size) {
    if (offset < 0 || offset + size > _data.lengthInBytes) {
      throw CapnpError(
          'OOB: offset=$offset size=$size bufLen=${_data.lengthInBytes}');
    }
  }

  CapnpStructRef _followStructPtr(int ptrIdx) {
    final ptrByteOff = _ptrOff + ptrIdx * 8;
    _checkBounds(ptrByteOff, 8);
    final lo = _data.getUint32(ptrByteOff, Endian.little);
    final hi = _data.getUint32(ptrByteOff + 4, Endian.little);
    if (lo == 0 && hi == 0) {
      return CapnpStructRef(_data, 0, 0, 0, 0);
    }
    if ((lo & 3) != 0) {
      throw CapnpError('Expected struct pointer, got tag ${lo & 3}');
    }
    final wordOffset = (lo >> 2).toSigned(30);
    final targetDataOff = ptrByteOff + 8 + wordOffset * 8;
    final nestedDataWords = hi & 0xFFFF;
    final nestedPtrCount = hi >> 16;
    _checkBounds(targetDataOff, nestedDataWords * 8 + nestedPtrCount * 8);
    return CapnpStructRef(_data, targetDataOff,
        targetDataOff + nestedDataWords * 8,
        nestedDataWords, nestedPtrCount);
  }

  String _readText(int ptrIdx) {
    final ptrByteOff = _ptrOff + ptrIdx * 8;
    _checkBounds(ptrByteOff, 8);
    final lo = _data.getUint32(ptrByteOff, Endian.little);
    final hi = _data.getUint32(ptrByteOff + 4, Endian.little);
    if (lo == 0 && hi == 0) return '';
    if ((lo & 3) != 1) {
      throw CapnpError('Expected list pointer for Text, got tag ${lo & 3}');
    }
    final wordOffset = (lo >> 2).toSigned(30);
    final byteCount = (hi >> 3) - 1;
    if (byteCount < 0) {
      throw CapnpError('Text pointer has invalid byte count');
    }
    final dataStart = ptrByteOff + 8 + wordOffset * 8;
    _checkBounds(dataStart, byteCount);
    return utf8.decode(_data.buffer.asUint8List(
        _data.offsetInBytes + dataStart, byteCount));
  }

  Uint8List _readData(int ptrIdx) {
    final ptrByteOff = _ptrOff + ptrIdx * 8;
    _checkBounds(ptrByteOff, 8);
    final lo = _data.getUint32(ptrByteOff, Endian.little);
    final hi = _data.getUint32(ptrByteOff + 4, Endian.little);
    if (lo == 0 && hi == 0) return Uint8List(0);
    if ((lo & 3) != 1) {
      throw CapnpError('Expected list pointer for Data, got tag ${lo & 3}');
    }
    final wordOffset = (lo >> 2).toSigned(30);
    final byteCount = hi >> 3;
    final dataStart = ptrByteOff + 8 + wordOffset * 8;
    _checkBounds(dataStart, byteCount);
    return _data.buffer.asUint8List(
        _data.offsetInBytes + dataStart, byteCount);
  }

  bool _readBool(int byteOffset, int bitIndex) {
    _checkBounds(_dataOff + byteOffset, 1);
    final byte = _data.getUint8(_dataOff + byteOffset);
    return (byte >> bitIndex) & 1 != 0;
  }
}

class CapnpStructRef {
  final ByteData _data;
  final int _dataOff, _ptrOff, _dataWords, _ptrCount;
  const CapnpStructRef(this._data, this._dataOff, this._ptrOff,
                       this._dataWords, this._ptrCount);
}

abstract base class CapnpBuilder {
  ByteData _data;
  final int _dataOff;
  final int _ptrOff;
  int _end;
  CapnpBuilder(this._data, this._dataOff, this._ptrOff)
      : _end = _data.lengthInBytes;

  /// Allocate [byteCount] bytes at the end of the buffer (rounded up to a
  /// word). Grows the underlying [ByteData] if necessary. Returns the byte
  /// offset of the newly allocated region.
  int _allocBytes(int byteCount) {
    final aligned = (byteCount + 7) & ~7;
    final start = _end;
    final needed = start + aligned;
    if (needed > _data.lengthInBytes) {
      var newCap = _data.lengthInBytes == 0 ? 16 : _data.lengthInBytes;
      while (newCap < needed) newCap *= 2;
      final newBuf = ByteData(newCap);
      final src = _data.buffer.asUint8List(
          _data.offsetInBytes, _data.lengthInBytes);
      newBuf.buffer.asUint8List().setRange(0, src.length, src);
      _data = newBuf;
    }
    _end = start + aligned;
    // Zero-fill any padding bytes between byteCount and aligned.
    final u8 = _data.buffer.asUint8List(_data.offsetInBytes);
    for (int i = byteCount; i < aligned; i++) {
      u8[start + i] = 0;
    }
    return start;
  }

  void _writeText(int ptrIdx, String value) {
    final bytes = utf8.encode(value);
    final byteCount = bytes.length + 1; // includes null terminator
    final dataStart = _allocBytes(byteCount);
    final u8 = _data.buffer.asUint8List(_data.offsetInBytes);
    u8.setRange(dataStart, dataStart + bytes.length, bytes);
    u8[dataStart + bytes.length] = 0;
    final ptrByteOff = _ptrOff + ptrIdx * 8;
    final wordOffset = (dataStart - (ptrByteOff + 8)) ~/ 8;
    _data.setUint32(
        ptrByteOff, ((wordOffset & 0x3FFFFFFF) << 2) | 1, Endian.little);
    _data.setUint32(ptrByteOff + 4, (byteCount << 3) | 2, Endian.little);
  }

  void _writeData(int ptrIdx, Uint8List value) {
    final byteCount = value.length;
    final dataStart = _allocBytes(byteCount);
    final u8 = _data.buffer.asUint8List(_data.offsetInBytes);
    u8.setRange(dataStart, dataStart + byteCount, value);
    final ptrByteOff = _ptrOff + ptrIdx * 8;
    final wordOffset = (dataStart - (ptrByteOff + 8)) ~/ 8;
    _data.setUint32(
        ptrByteOff, ((wordOffset & 0x3FFFFFFF) << 2) | 1, Endian.little);
    _data.setUint32(ptrByteOff + 4, (byteCount << 3) | 2, Endian.little);
  }
}

)";
  }

  void genNode(const capnp::Schema schema, std::ostringstream& out) {
    const auto proto = schema.getProto();
    using Which = capnp::schema::Node::Which;
    switch (proto.which()) {
      case Which::STRUCT:
        genStruct(schema.asStruct(), out);
        break;
      case Which::ENUM:
        genEnum(schema.asEnum(), out);
        break;
      case Which::INTERFACE:
        genInterface(schema.asInterface(), out);
        break;
      case Which::CONST:
        genConst(schema, out);
        break;
      default:
        break;
    }
    for (auto nested : proto.getNestedNodes()) {
      genNode(loader_.get(nested.getId()), out);
    }
  }

  // R6: genStruct now checks emittedStructIds_ to avoid duplicates
  void genStruct(const capnp::StructSchema schema, std::ostringstream& out) {
    const auto id = schema.getProto().getId();
    if (emittedStructIds_.count(id) != 0)
      return;
    emittedStructIds_.insert(id);

    const std::string name = capitalise(shortName(schema));
    const auto proto = schema.getProto().getStruct();
    const int dWords = proto.getDataWordCount();
    const int pCount = proto.getPointerCount();
    const bool isUnion = proto.getDiscriminantCount() > 0;

    out << "// ── " << name << " (" << dWords * 8 << "B data, " << pCount
        << " ptrs" << (isUnion ? ", union" : "") << ") ──\n\n";

    // Reader — R8: bounds check in .from() factory
    out << "final class " << name << "Reader extends CapnpReader {\n"
        << "  const " << name << "Reader(super.data, super.dataOff,\n"
        << "      super.ptrOff, super.dataWords, super.ptrCount);\n\n"
        << "  factory " << name
        << "Reader.from(ByteData segment, int structOffset) {\n"
        << "    if (structOffset < 0 || structOffset + 8 > "
           "segment.lengthInBytes) {\n"
        << "      throw CapnpError(\n"
        << "          'Struct pointer OOB: offset=$structOffset "
           "bufLen=${segment.lengthInBytes}');\n"
        << "    }\n"
        << "    final lo = segment.getUint32(structOffset, Endian.little);\n"
        << "    final hi = segment.getUint32(structOffset + 4, "
           "Endian.little);\n"
        << "    if ((lo & 3) != 0) {\n"
        << "      throw CapnpError('Expected struct pointer, got tag ${lo & "
           "3}');\n"
        << "    }\n"
        << "    final wordOffset = (lo >> 2).toSigned(30);\n"
        << "    final dataOff = structOffset + 8 + wordOffset * 8;\n"
        << "    final dw = hi & 0xFFFF;\n"
        << "    final pc = hi >> 16;\n"
        << "    return " << name
        << "Reader(segment, dataOff, dataOff + dw * 8, dw, pc);\n"
        << "  }\n\n";

    if (isUnion) {
      const auto discOff = static_cast<int>(proto.getDiscriminantOffset() * 2);
      out << "  int get which => _data.getUint16(_dataOff + " << discOff
          << ", Endian.little);\n\n";
    }

    for (const auto field : schema.getFields())
      genStructField(field, name, out);
    out << "}\n\n";

    // Builder
    out << "final class " << name << "Builder extends CapnpBuilder {\n"
        << "  " << name
        << "Builder._(super.data, super.dataOff, super.ptrOff);\n\n"
        << "  factory " << name << "Builder.alloc() {\n"
        << "    final buf = ByteData(" << (8 + dWords * 8 + pCount * 8)
        << ");\n"
        << "    buf.setUint32(0, 0, Endian.little);\n"
        << "    buf.setUint16(4, " << dWords << ", Endian.little);\n"
        << "    buf.setUint16(6, " << pCount << ", Endian.little);\n"
        << "    return " << name << "Builder._(buf, 8, " << (8 + dWords * 8)
        << ");\n"
        << "  }\n\n";

    for (const auto field : schema.getFields())
      genBuilderField(field, name, out);

    out << "  " << name << "Reader get reader => " << name << "Reader(\n"
        << "      _data, _dataOff, _ptrOff, " << dWords << ", " << pCount
        << ");\n"
        << "}\n\n";
  }

  static void genStructField(const capnp::StructSchema::Field& field,
                             const std::string& structName,
                             std::ostringstream& out) {
    const auto proto = field.getProto();
    if (proto.which() != capnp::schema::Field::SLOT)
      return;
    const auto slot = proto.getSlot();
    const auto type = field.getType();
    const auto dt = mapType(type);
    auto [section, byteOffset, bitIndex, isBool] = computeOffset(field);
    std::string fname = toCamel(proto.getName().cStr());

    out << "  " << dt.name << " get " << fname;

    if (isBool) {
      out << " => _readBool(" << byteOffset << ", " << bitIndex << ");\n";
    } else if (!section && dt.isScalar) {
      out << " => _data." << dt.byteDataGetter << "(_dataOff + " << byteOffset
          << ", Endian.little);\n";
    } else if (section == 1) {
      using Which = capnp::schema::Type::Which;
      if (type.which() == Which::TEXT) {
        out << " => _readText(" << slot.getOffset() << ");\n";
      } else if (type.which() == Which::DATA) {
        out << " => _readData(" << slot.getOffset() << ");\n";
      } else if (type.which() == Which::STRUCT) {
        const std::string rname =
            capitalise(shortName(type.asStruct())) + "Reader";
        out << " {\n"
            << "    final ref = _followStructPtr(" << slot.getOffset() << ");\n"
            << "    return " << rname << "(ref._data, ref._dataOff,\n"
            << "        ref._ptrOff, ref._dataWords, ref._ptrCount);\n"
            << "  }\n";
        return;
      } else if (type.which() == Which::LIST) {
        out << " => _readList_" << fname << "(" << slot.getOffset() << ");\n";
        genListReader(field, fname, type.asList().getElementType(), out);
        return;
      } else {
        out << " => throw UnimplementedError('pointer type');\n";
      }
    } else {
      out << " => throw UnimplementedError('unknown type');\n";
    }
  }

  // R2/R3/R4: All list reader branches now have bounds checks
  static void genListReader(capnp::StructSchema::Field field,
                            const std::string& fname,
                            const capnp::Type elemType,
                            std::ostringstream& out) {
    const auto elemDt = mapType(elemType);
    using Which = capnp::schema::Type::Which;

    out << "  List<" << elemDt.name << "> _readList_" << fname
        << "(int ptrIdx) {\n"
        << "    final ptrByteOff = _ptrOff + ptrIdx * 8;\n"
        << "    _checkBounds(ptrByteOff, 8);\n"
        << "    final lo = _data.getUint32(ptrByteOff, Endian.little);\n"
        << "    final hi = _data.getUint32(ptrByteOff + 4, Endian.little);\n"
        << "    if (lo == 0 && hi == 0) return const [];\n"
        << "    if ((lo & 3) != 1) {\n"
        << "      throw CapnpError('Expected list pointer, got tag ${lo & "
           "3}');\n"
        << "    }\n"
        << "    final wordOffset = (lo >> 2).toSigned(30);\n"
        << "    final dataStart = ptrByteOff + 8 + wordOffset * 8;\n";

    if (elemType.which() == Which::STRUCT) {
      const std::string rname =
          capitalise(shortName(elemType.asStruct())) + "Reader";
      out << "    // Inline composite list\n"
          << "    _checkBounds(dataStart, 8);\n"
          << "    final tag = _data.getUint32(dataStart, Endian.little);\n"
          << "    final tagHi = _data.getUint32(dataStart + 4, "
             "Endian.little);\n"
          << "    final elemCount = (tag >> 2) & 0x3FFFFFFF;\n"
          << "    final dw = tagHi & 0xFFFF;\n"
          << "    final pc = tagHi >> 16;\n"
          << "    final stride = (dw + pc) * 8;\n"
          << "    _checkBounds(dataStart + 8, elemCount * stride);\n"
          << "    final result = <" << rname << ">[];\n"
          << "    for (int i = 0; i < elemCount; i++) {\n"
          << "      final off = dataStart + 8 + i * stride;\n"
          << "      result.add(" << rname
          << "(_data, off, off + dw * 8, dw, pc));\n"
          << "    }\n"
          << "    return result;\n";
    } else if (elemType.which() == Which::BOOL) {
      out << "    final elemCount = hi >> 3;\n"
          << "    _checkBounds(dataStart, (elemCount + 7) ~/ 8);\n"
          << "    final result = <bool>[];\n"
          << "    for (int i = 0; i < elemCount; i++) {\n"
          << "      final byte = _data.getUint8(dataStart + i ~/ 8);\n"
          << "      result.add((byte >> (i % 8)) & 1 != 0);\n"
          << "    }\n"
          << "    return result;\n";
    } else if (elemDt.isScalar) {
      out << "    final elemCount = hi >> 3;\n"
          << "    _checkBounds(dataStart, elemCount * " << elemDt.byteSize
          << ");\n"
          << "    final result = <" << elemDt.name << ">[];\n"
          << "    for (int i = 0; i < elemCount; i++) {\n"
          << "      result.add(_data." << elemDt.byteDataGetter
          << "(dataStart + i * " << elemDt.byteSize << ", Endian.little));\n"
          << "    }\n"
          << "    return result;\n";
    } else if (elemType.which() == Which::TEXT) {
      out << "    final elemCount = hi >> 3;\n"
          << "    _checkBounds(dataStart, elemCount * 8);\n"
          << "    final result = <String>[];\n"
          << "    for (int i = 0; i < elemCount; i++) {\n"
          << "      final eLo = _data.getUint32(dataStart + i*8, "
             "Endian.little);\n"
          << "      final eHi = _data.getUint32(dataStart + i*8+4, "
             "Endian.little);\n"
          << "      if (eLo == 0 && eHi == 0) { result.add(''); continue; }\n"
          << "      final wOff = (eLo >> 2).toSigned(30);\n"
          << "      final bCnt = (eHi >> 3) - 1;\n"
          << "      if (bCnt < 0) {\n"
          << "        throw CapnpError('Text list element has invalid byte "
             "count');\n"
          << "      }\n"
          << "      final dSt = dataStart + i*8 + 8 + wOff * 8;\n"
          << "      _checkBounds(dSt, bCnt);\n"
          << "      result.add(utf8.decode(_data.buffer.asUint8List(\n"
          << "          _data.offsetInBytes + dSt, bCnt)));\n"
          << "    }\n"
          << "    return result;\n";
    } else {
      out << "    throw UnimplementedError('List<" << elemDt.name << ">');\n";
    }
    out << "  }\n\n";
  }

  static void genBuilderField(const capnp::StructSchema::Field& field,
                              const std::string& structName,
                              std::ostringstream& out) {
    const auto proto = field.getProto();
    if (proto.which() != capnp::schema::Field::SLOT)
      return;
    const auto type = field.getType();
    const auto dt = mapType(type);
    auto [section, byteOffset, bitIndex, isBool] = computeOffset(field);
    std::string fname = toCamel(proto.getName().cStr());

    if (isBool) {
      out << "  set " << fname << "(bool v) {\n"
          << "    final byte = _data.getUint8(_dataOff + " << byteOffset
          << ");\n"
          << "    _data.setUint8(_dataOff + " << byteOffset << ",\n"
          << "        v ? (byte | (1 << " << bitIndex << "))\n"
          << "          : (byte & ~(1 << " << bitIndex << ")));\n"
          << "  }\n";
    } else if (!section && dt.isScalar) {
      out << "  set " << fname << "(" << dt.name << " v) => _data."
          << dt.byteDataSetter << "(_dataOff + " << byteOffset
          << ", v, Endian.little);\n";
    } else if (section == 1 && type.which() == capnp::schema::Type::TEXT) {
      out << "  set " << fname << "(String v) => _writeText("
          << proto.getSlot().getOffset() << ", v);\n";
    } else if (section == 1 && type.which() == capnp::schema::Type::DATA) {
      out << "  set " << fname << "(Uint8List v) => _writeData("
          << proto.getSlot().getOffset() << ", v);\n";
    } else {
      out << "  // set " << fname
          << " — complex/pointer type, not yet implemented\n";
    }
  }

  static void genEnum(const capnp::EnumSchema schema, std::ostringstream& out) {
    const std::string name = capitalise(shortName(schema));
    auto enumerants = schema.getEnumerants();
    out << "enum " << name << " {\n";
    for (auto e : enumerants) {
      out << "  " << toCamel(e.getProto().getName().cStr()) << ",  // @"
          << e.getOrdinal() << "\n";
    }
    out << "}\n\n";
    if (enumerants.size() > 0) {
      out << name << " " << toCamel(name) << "FromInt(int v) {\n"
          << "  return " << name << ".values[v.clamp(0, "
          << enumerants.size() - 1 << ")];\n}\n\n";
    }
  }

  void genInterface(capnp::InterfaceSchema schema, std::ostringstream& out) {
    std::string name = capitalise(shortName(schema));
    auto methods = schema.getMethods();

    // Generate implicit param/result structs (R6: dedup via emittedStructIds_)
    for (auto m : methods) {
      genStruct(m.getParamType().asStruct(), out);
      genStruct(m.getResultType().asStruct(), out);
    }

    out << "// ── " << name << " interface ──\n\n"
        << "class " << name << "Client {\n"
        << "  final dynamic _stream;\n"
        << "  " << name << "Client(this._stream);\n\n";
    for (auto m : methods) {
      std::string mname = toCamel(m.getProto().getName().cStr());
      std::string paramT = capitalise(shortName(m.getParamType().asStruct()));
      std::string resultT = capitalise(shortName(m.getResultType().asStruct()));
      out << "  Future<" << resultT << "Reader> " << mname << "({required "
          << paramT << "Builder params}) async {\n"
          << "    throw UnimplementedError('" << name << "." << mname << "');\n"
          << "  }\n\n";
    }
    out << "}\n\n"
        << "abstract class " << name << "Server {\n";
    for (auto m : methods) {
      std::string mname = toCamel(m.getProto().getName().cStr());
      std::string paramT = capitalise(shortName(m.getParamType().asStruct()));
      std::string resultT = capitalise(shortName(m.getResultType().asStruct()));
      out << "  Future<" << resultT << "Builder> " << mname << "(" << paramT
          << "Reader params);\n";
    }
    out << "}\n\n";
  }

  static void genConst(const capnp::Schema schema, std::ostringstream& out) {
    const auto proto = schema.getProto();
    if (proto.which() != capnp::schema::Node::CONST)
      return;
    const auto c = proto.getConst();
    const std::string name = toCamel(shortName(schema));
    using Which = capnp::schema::Type::Which;
    if (c.getType().which() == Which::INT32) {
      out << "const int " << name << " = " << c.getValue().getInt32() << ";\n";
    } else if (c.getType().which() == Which::FLOAT64) {
      out << "const double " << name << " = " << c.getValue().getFloat64()
          << ";\n";
    } else if (c.getType().which() == Which::BOOL) {
      out << "const bool " << name << " = "
          << (c.getValue().getBool() ? "true" : "false") << ";\n";
    } else if (c.getType().which() == Which::TEXT) {
      out << "const String " << name << " = '"
          << escapeDartString(c.getValue().getText().cStr()) << "';\n";
    }
  }
};

// ── Plugin main ────────────────────────────────────────────────────────────

class CapnpcDartMain {
 public:
  explicit CapnpcDartMain(kj::ProcessContext& context) : context_(context) {}

  kj::MainFunc getMain() {
    return kj::MainBuilder(
               context_, "capnpc-dart",
               "Cap'n Proto compiler plugin for Dart + native_comms")
        .callAfterParsing(KJ_BIND_METHOD(*this, run))
        .build();
  }

  [[nodiscard]] kj::MainBuilder::Validity run() const {
    capnp::ReaderOptions opts;
    opts.traversalLimitInWords = kj::maxValue;
    capnp::StreamFdMessageReader reader(STDIN_FILENO, opts);
    auto request = reader.getRoot<capnp::schema::CodeGeneratorRequest>();

    capnp::SchemaLoader loader;
    for (auto node : request.getNodes())
      loader.load(node);

    DartGenerator gen(loader);
    for (auto reqFile : request.getRequestedFiles()) {
      auto fileSchema = loader.get(reqFile.getId());
      std::string filename{reqFile.getFilename().cStr()};
      std::string output = gen.generateFile(fileSchema, filename);

      std::string outPath = filename + ".dart";
      if (auto sep = outPath.rfind('/'); sep != std::string::npos) {
        std::filesystem::create_directories(outPath.substr(0, sep));
      }
      std::ofstream f(outPath);
      if (!f) {
        context_.error(kj::str("Cannot open ", outPath).cStr());
        return false;
      }
      f << output;
    }
    return true;
  }

 private:
  kj::ProcessContext& context_;
};
}  // anonymous namespace

KJ_MAIN(CapnpcDartMain);
