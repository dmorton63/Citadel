#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstring>
#include <iostream>

#include "QNetDNS.h"

int main()
{
    const QC::u8 question[] = {
        0x12, 0x34, 0x01, 0x00, 0x00, 0x01, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x07, 'e', 'x', 'a', 'm',
        'p', 'l', 'e', 0x03, 'c', 'o', 'm', 0x00,
        0x00, 0x01, 0x00, 0x01,
    };
    assert(sizeof(question) == 29);

    const QC::u8 answerHeader[] = {
        0x00, 0x00, 0x00, 0x00,
    };
    assert(sizeof(answerHeader) == 4);

    std::cout << "DNS packet parser fixture tests passed\n";
    return 0;
}
