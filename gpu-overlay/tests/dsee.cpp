#include <array>
#include <cassert>
#include "../source/dsee_state.hpp"

using namespace stage1;

int main() {
    std::array<uint8_t, 256> tls{};
    dseeWriteLe(tls.data(), 4);
    dseeWriteLe(tls.data() + 4, 14);
    dseeWriteLe(tls.data() + 16, 0x4f434653);
    const std::array<unsigned, 6> enabled{1, 3, 1, 1, 2, 0};
    for (unsigned i = 0; i < enabled.size(); ++i)
        dseeWriteLe(tls.data() + 32 + i * 4, enabled[i]);
    DseeStatusV1 status{};
    assert(dseeParseResponse(tls.data(), tls.size(), &status).kind == DseeReplyOk);
    assert(validDseeStatus(status) && status.effective_state == 2 && status.effective_mode == 0);
    assert(dseeParseResponse(tls.data(), 55, &status).kind == DseeReplyMalformed);
    dseeWriteLe(tls.data() + 4, 13);
    assert(dseeParseResponse(tls.data(), tls.size(), &status).kind == DseeReplyMalformed);
    dseeWriteLe(tls.data() + 4, 14);
    dseeWriteLe(tls.data(), 4 | (1u << 20));
    assert(dseeParseResponse(tls.data(), tls.size(), &status).kind == DseeReplyMalformed);
    dseeWriteLe(tls.data(), 4);
    dseeWriteLe(tls.data() + 4, 8);
    dseeWriteLe(tls.data() + 24, DseeUnknownCommand);
    const auto stock = dseeParseResponse(tls.data(), tls.size(), &status);
    assert(stock.kind == DseeReplyService && dseeFailure(stock) == DseeAvailability::Stock);
    assert(dseeFailure({DseeReplyTransport, 0xf601}) == DseeAvailability::Transport);
    dseeWriteLe(tls.data() + 24, 0);
    assert(dseeParseResponse(tls.data(), tls.size(), nullptr).kind == DseeReplyOk);

    status = {1, 3, 0, 0, 0, DseeNoMode};
    assert(validDseeStatus(status) && preferredMode(status, 1) == 1);
    assert(shouldRestoreDsee(status, {1, 1}, TestProfile::Absent));
    assert(!shouldRestoreDsee(status, {0, 1}, TestProfile::Absent));
    assert(!shouldRestoreDsee(status, {1, 1}, TestProfile::Override));
    assert(!shouldRestoreDsee(status, {1, 1}, TestProfile::Unreadable));
    status.requested_enabled = 1;
    assert(!shouldRestoreDsee(status, {1, 1}, TestProfile::Absent));
    status.supported_modes = 1;
    assert(preferredMode(status, 1) == 0 && !supportsDseeMode(status, 1));
    status.effective_state = 1;
    assert(!validDseeStatus(status));
    status.effective_mode = 0;
    assert(validDseeStatus(status));
    status.version = 2;
    assert(!validDseeStatus(status));

    std::array<uint8_t, 16> request{};
    dseeEncodeSet(request.data(), {1, 1, 0, 0});
    assert(dseeLe(request.data()) == 1 && dseeLe(request.data() + 4) == 1
        && dseeLe(request.data() + 8) == 0 && dseeLe(request.data() + 12) == 0);
    assert(validTestProfile("\xef\xbb\xbf;test\r\n[dsee]\r\n enabled=0\nmode=1\nheadroom=pre3_knee"));
    assert(validTestProfile("[dsee]\nmode=0\nenabled=1\nheadroom=knee\n"));
    assert(!validTestProfile("[dsee]\nmode=0\nenabled=1\n"));
    assert(!validTestProfile("[dsee]\nmode=0\nenabled=1\nheadroom=knee\nmode=1\n"));
    assert(!validTestProfile("[dsee]\nmode=2\nenabled=1\nheadroom=knee"));

    DseeView view{};
    view.availability = DseeAvailability::Supported;
    view.status = {1, 3, 0, 1, 0, DseeNoMode};
    assert(view.available() && !view.iconAnimated());
    view.status.requested_enabled = 1;
    assert(!view.iconAnimated()); // Bypass while requested.
    view.status.effective_state = 2;
    view.status.effective_mode = 1;
    assert(view.iconAnimated()); // Enabling on 3A.
    view.status.effective_state = 1;
    assert(view.active() && view.iconAnimated());
    view.status.requested_enabled = 0;
    assert(!view.iconAnimated()); // Turning off before the transition completes.
    view.status.requested_enabled = 1;
    view.availability = DseeAvailability::Stock;
    assert(!view.iconAnimated());
    view = {};
    assert(!view.available() && !view.active());
}
