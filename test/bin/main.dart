/// SPDX-License-Identifier: Apache-2.0
/// Copyright (c) 2026 Joel Winarske
///
import 'dart:io';
import 'dart:typed_data';
import '../addressbook.capnp.dart';

/// Quick smoke test: read a Cap'n Proto binary file and print the contents.
/// Usage: dart run bin/main.dart test_addressbook.bin
void main(List<String> args) {
  if (args.isEmpty) {
    print('Usage: dart run bin/main.dart <capnp-binary-file>');
    exit(1);
  }

  final bytes = File(args[0]).readAsBytesSync();
  final bd = ByteData.sublistView(bytes);

  // Cap'n Proto standard serialization: segment table then segments.
  // First 4 bytes: segment count - 1 (little-endian uint32)
  final segCount = bd.getUint32(0, Endian.little) + 1;
  print('Segments: $segCount');

  // Read segment sizes (each uint32, in words)
  final segSizes = <int>[];
  for (int i = 0; i < segCount; i++) {
    segSizes.add(bd.getUint32(4 + i * 4, Endian.little));
  }
  print('Segment sizes (words): $segSizes');

  // Header size: 4 + segCount*4, padded to 8-byte boundary
  var headerBytes = 4 + segCount * 4;
  if (headerBytes % 8 != 0) headerBytes += 4; // padding

  // First segment starts at headerBytes
  final seg0 = ByteData.sublistView(bytes, headerBytes, headerBytes + segSizes[0] * 8);

  // Root pointer is at offset 0 of segment 0
  final book = AddressBookReader.from(seg0, 0);
  final people = book.people;
  print('People count: ${people.length}');

  for (int i = 0; i < people.length; i++) {
    final p = people[i];
    print('  Person $i:');
    print('    name:  ${p.name}');
    print('    email: ${p.email}');
    print('    id:    ${p.id}');
    final phones = p.phones;
    print('    phones (${phones.length}):');
    for (int j = 0; j < phones.length; j++) {
      final ph = phones[j];
      print('      [$j] number=${ph.number}, type=${ph.type}');
    }
  }
}
