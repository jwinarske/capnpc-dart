@0xdbb9ad1f14bf0b36;

struct Person {
  name    @0 :Text;
  email   @1 :Text;
  id      @2 :Int32;
  phones  @3 :List(PhoneNumber);

  struct PhoneNumber {
    number @0 :Text;
    type   @1 :Type;

    enum Type {
      mobile @0;
      home   @1;
      work   @2;
    }
  }
}

struct AddressBook {
  people @0 :List(Person);
}

interface Contacts {
  lookup @0 (id :Int32) -> (person :Person);
  save   @1 (person :Person) -> ();
}
