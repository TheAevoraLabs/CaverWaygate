// SPDX-License-Identifier: GPL-3.0-only
#include "text_entry.h"
#include <cassert>
using swordfare::runner::TextEntry;
int main() {
    TextEntry buffer;
    buffer.open("Player");
    assert(buffer.active() && buffer.original()=="Player");
    buffer.select_all();
    assert(buffer.replace("A\xc3\xa9\xf0\x9f\x99\x82"));
    assert(buffer.erase(true) && buffer.text()=="A\xc3\xa9");
    buffer.move(-1,true);
    assert(buffer.selection()=="\xc3\xa9");
    assert(buffer.replace("B") && buffer.text()=="AB");
    buffer.move(-1,false,true);
    assert(buffer.erase(false) && buffer.text()=="B");
    assert(!buffer.replace("\xc0\x80") && !buffer.replace("\xed\xa0\x80"));
    assert(!buffer.replace("line\n") && !buffer.replace(std::string(TextEntry::limit+1,'x')));
    buffer.close();
    assert(!buffer.active());
}
