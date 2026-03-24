/// SPDX-License-Identifier: Apache-2.0
/// Copyright (c) 2026 Joel Winarske
///
import 'dart:io';
import 'dart:typed_data';
import 'package:test/test.dart';
import '../addressbook.capnp.dart';

/// Parse standard Cap'n Proto serialization into segment 0 ByteData.
ByteData loadSegment0(String path) {
  final bytes = File(path).readAsBytesSync();
  final bd = ByteData.sublistView(bytes);
  final segCount = bd.getUint32(0, Endian.little) + 1;
  final seg0Words = bd.getUint32(4, Endian.little);
  var headerBytes = 4 + segCount * 4;
  if (headerBytes % 8 != 0) headerBytes += 4;
  return ByteData.sublistView(bytes, headerBytes, headerBytes + seg0Words * 8);
}

void main() {
  late ByteData seg0;

  setUpAll(() {
    seg0 = loadSegment0('test_addressbook.bin');
  });

  test('AddressBook root pointer decodes', () {
    final book = AddressBookReader.from(seg0, 0);
    expect(book, isNotNull);
  });

  test('people list has 2 entries', () {
    final book = AddressBookReader.from(seg0, 0);
    expect(book.people.length, 2);
  });

  test('Person 0 (Alice) fields', () {
    final book = AddressBookReader.from(seg0, 0);
    final alice = book.people[0];
    expect(alice.name, 'Alice');
    expect(alice.email, 'alice@example.com');
    expect(alice.id, 42);
  });

  test('Person 1 (Bob) fields', () {
    final book = AddressBookReader.from(seg0, 0);
    final bob = book.people[1];
    expect(bob.name, 'Bob');
    expect(bob.email, 'bob@example.com');
    expect(bob.id, 99);
  });

  test('Alice phone numbers', () {
    final book = AddressBookReader.from(seg0, 0);
    final phones = book.people[0].phones;
    expect(phones.length, 2);
    expect(phones[0].number, '+1-555-0100');
    expect(phones[0].type, 0); // MOBILE = 0
    expect(phones[1].number, '+1-555-0101');
    expect(phones[1].type, 2); // WORK = 2
  });

  test('Bob phone numbers', () {
    final book = AddressBookReader.from(seg0, 0);
    final phones = book.people[1].phones;
    expect(phones.length, 1);
    expect(phones[0].number, '+1-555-0200');
    expect(phones[0].type, 1); // HOME = 1
  });

  test('PersonBuilder scalar fields', () {
    final builder = PersonBuilder.alloc();
    builder.id = 123;
    final reader = builder.reader;
    expect(reader.id, 123);
  });

  test('null pointer returns empty string', () {
    // A zeroed-out struct should return empty strings for text fields
    final buf = ByteData(8 + 8 + 24); // ptr + 1 data word + 3 pointer slots
    // struct pointer: tag=0, offset=0, dataWords=1, ptrCount=3
    buf.setUint32(0, 0, Endian.little);
    buf.setUint16(4, 1, Endian.little);
    buf.setUint16(6, 3, Endian.little);
    final reader = PersonReader.from(buf, 0);
    expect(reader.name, '');
    expect(reader.email, '');
    expect(reader.id, 0);
  });

  test('CapnpError on invalid struct pointer tag', () {
    final buf = ByteData(8);
    buf.setUint32(0, 1, Endian.little); // tag = 1 (list, not struct)
    expect(() => PersonReader.from(buf, 0), throwsA(isA<CapnpError>()));
  });

  test('OOB check triggers on truncated buffer', () {
    final buf = ByteData(4); // too small for a pointer
    expect(
      () => PersonReader.from(buf, 0),
      throwsA(isA<CapnpError>()),
    );
  });
}
