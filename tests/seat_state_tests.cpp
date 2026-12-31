#include "../sdk/util/seat/SeatState.h"

#include <fstream>
#include <iostream>
#include <iterator>
#include <string>

using namespace nsdk::util::seat;

namespace
{
    int g_failures = 0;

    void Expect(bool condition, const char* what)
    {
        if (!condition)
        {
            ++g_failures;
            std::cerr << "FAIL: " << what << "\n";
        }
    }
}

int main(int argc, char** argv)
{
    // seat_state_tests <file> <session>: parse a seat file written by the
    // game seat, to check both sides agree on the format.
    if (argc == 3)
    {
        std::ifstream in(argv[1], std::ios::binary);
        const std::string content((std::istreambuf_iterator<char>(in)),
                                  std::istreambuf_iterator<char>());
        const SeatState state = ParseSeatStateFile(content, argv[2]);
        std::cout << SeatStateName(state) << "\n";
        return state == SeatState::UNKNOWN ? 1 : 0;
    }

    Expect(ParseSeatStateFile("SESSION_ID=sess_1\nSTATE=TITLE_RUNNING\n", "sess_1") ==
               SeatState::TITLE_RUNNING,
           "parses the state for the matching session");

    Expect(ParseSeatStateFile("SESSION_ID=sess_1\r\nSTATE=TITLE_EXITED\r\n", "sess_1") ==
               SeatState::TITLE_EXITED,
           "accepts CRLF files written by PowerShell");

    Expect(ParseSeatStateFile("SESSION_ID=sess_old\nSTATE=TITLE_EXITED\n", "sess_1") ==
               SeatState::UNKNOWN,
           "ignores a file written for another session");

    Expect(ParseSeatStateFile("STATE=LAUNCHER_OPEN\n", "") == SeatState::LAUNCHER_OPEN,
           "accepts any session on an un-orchestrated VM");

    Expect(ParseSeatStateFile("STATE=LAUNCHER_OPEN\n", "sess_1") == SeatState::UNKNOWN,
           "requires SESSION_ID when the server knows its session");

    Expect(ParseSeatStateFile("SESSION_ID=sess_1\nSTATE=REBOOT\n", "sess_1") ==
               SeatState::UNKNOWN,
           "rejects states outside the contract");

    Expect(ParseSeatStateFile("SESSION_ID=sess_1\nSTATE=TITLE_RUNNING\nSTATE=TITLE_EXITED\n",
                              "sess_1") == SeatState::UNKNOWN,
           "rejects a repeated STATE line");

    Expect(ParseSeatStateFile("SESSION_ID=sess_1\nSTATE=TITLE_RUNNING\nCOMMAND=calc\n",
                              "sess_1") == SeatState::UNKNOWN,
           "rejects unknown keys");

    Expect(ParseSeatStateFile("SESSION_ID=sess_1\nTITLE_EXITED\n", "sess_1") ==
               SeatState::UNKNOWN,
           "rejects lines without a key");

    Expect(ParseSeatStateFile(std::string(SEAT_STATE_FILE_MAX_BYTES + 1, 'A'), "") ==
               SeatState::UNKNOWN,
           "rejects oversized files");

    Expect(ParseSeatStateFile("", "") == SeatState::UNKNOWN, "rejects an empty file");

    const auto message = BuildSeatStateMessage(SeatState::TITLE_EXITED);
    Expect(message[0] == 0xCA && message[1] == 1 && message[2] == 4,
           "encodes the 0xCA control message");

    Expect(SeatStateFromName(SeatStateName(SeatState::TITLE_RUNNING)) ==
               SeatState::TITLE_RUNNING,
           "state names round-trip");

    if (g_failures == 0)
        std::cout << "seat_state_tests: all passed\n";
    return g_failures == 0 ? 0 : 1;
}
