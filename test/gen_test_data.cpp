// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 Joel Winarske
//
// gen_test_data.cpp — writes a test Cap'n Proto message to stdout
// Build: g++ -std=c++23 -o gen_test_data gen_test_data.cpp $(pkg-config
// --cflags --libs capnp) -lkj

#include <capnp/message.h>
#include <capnp/serialize.h>
#include <kj/io.h>
#include <unistd.h>

// We need the compiled schema. Generate it:
//   capnp compile -oc++ addressbook.capnp
#include "addressbook.capnp.h"

int main() {
  capnp::MallocMessageBuilder message;
  auto book = message.initRoot<AddressBook>();
  auto people = book.initPeople(2);

  // Person 0
  auto alice = people[0];
  alice.setName("Alice");
  alice.setEmail("alice@example.com");
  alice.setId(42);
  auto phones0 = alice.initPhones(2);
  phones0[0].setNumber("+1-555-0100");
  phones0[0].setType(Person::PhoneNumber::Type::MOBILE);
  phones0[1].setNumber("+1-555-0101");
  phones0[1].setType(Person::PhoneNumber::Type::WORK);

  // Person 1
  auto bob = people[1];
  bob.setName("Bob");
  bob.setEmail("bob@example.com");
  bob.setId(99);
  auto phones1 = bob.initPhones(1);
  phones1[0].setNumber("+1-555-0200");
  phones1[0].setType(Person::PhoneNumber::Type::HOME);

  kj::FdOutputStream out(STDOUT_FILENO);
  capnp::writeMessage(out, message);
  return 0;
}
