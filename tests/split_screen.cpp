// Split-screen geometry and the parent/child socket protocol.
#include "streaming/splitscreen/splitlayout.h"
#include "streaming/splitscreen/splitprotocol.h"

#include <cassert>
#include <cstdio>
#include <cstring>

#include <fcntl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

using namespace SplitScreen;

static void testSideRects()
{
    // Side by side: the divider sits between the halves, the odd pixel goes right
    Rect left = sideRect(Layout::Vertical, Side::First, 1920, 1080, 4);
    Rect right = sideRect(Layout::Vertical, Side::Second, 1920, 1080, 4);
    assert((left == Rect{ 0, 0, 958, 1080 }));
    assert((right == Rect{ 962, 0, 958, 1080 }));
    Rect oddRight = sideRect(Layout::Vertical, Side::Second, 1921, 1080, 4);
    assert(oddRight.x == 962 && oddRight.w == 959);

    // Top and bottom
    Rect top = sideRect(Layout::Horizontal, Side::First, 1920, 1080, 2);
    Rect bottom = sideRect(Layout::Horizontal, Side::Second, 1920, 1080, 2);
    assert((top == Rect{ 0, 0, 1920, 539 }));
    assert((bottom == Rect{ 0, 541, 1920, 539 }));

    // Degenerate windows never produce negative sizes
    Rect tiny = sideRect(Layout::Vertical, Side::Second, 3, 3, 10);
    assert(tiny.w >= 0 && tiny.h >= 0);

    assert(sideAt(Layout::Vertical, 1920, 1080, 4, 100, 100) == 0);
    assert(sideAt(Layout::Vertical, 1920, 1080, 4, 960, 100) == -1);
    assert(sideAt(Layout::Vertical, 1920, 1080, 4, 1900, 100) == 1);
    assert(sideAt(Layout::Horizontal, 1920, 1080, 2, 100, 1000) == 1);
}

static void testStreamSize()
{
    int w, h;
    sideStreamSize(Layout::Vertical, 1920, 1080, w, h);
    assert(w == 960 && h == 1080);
    sideStreamSize(Layout::Horizontal, 1920, 1080, w, h);
    assert(w == 1920 && h == 540);

    // Halves are rounded down to even dimensions for the encoder
    sideStreamSize(Layout::Vertical, 1366, 768, w, h);
    assert(w == 682 && h == 768);
    sideStreamSize(Layout::Horizontal, 2560, 1438, w, h);
    assert(w == 2560 && h == 718);
    sideStreamSize(Layout::Vertical, 3, 3, w, h);
    assert(w >= 2 && h >= 2 && w % 2 == 0 && h % 2 == 0);
}

static void testBandwidthShares()
{
    assert(sideBitrateKbps(650000, Side::First) == 325000);
    assert(sideBitrateKbps(650000, Side::Second) == 325000);
    assert(sideBitrateKbps(650001, Side::First) + sideBitrateKbps(650001, Side::Second) == 650001);
    assert(sideLinkMbps(2500) == 1250);
    assert(sideLinkMbps(1000) == 500);
    assert(sideLinkMbps(1) == 0);
    assert(sideLinkMbps(0) == 0);
    assert(limitSideBitrateKbps(325000, 1000) == 325000);
    assert(limitSideBitrateKbps(500000, 1000) == 350000);
    assert(limitSideBitrateKbps(1000000, 2500) == 875000);
    assert(limitSideBitrateKbps(1000, 1) == 350);
    assert(limitSideBitrateKbps(500000, 0) == 500000);
}

static void testFitRect()
{
    // 960x1080 in a 958x1080 side: width-limited, centered vertically
    Rect fitted = fitRect(960, 1080, Rect{ 0, 0, 958, 1080 });
    assert(fitted.w == 958 && fitted.h == 1077 && fitted.y == 1);

    // A 16:9 stream in a tall side is letterboxed
    fitted = fitRect(1920, 1080, Rect{ 100, 0, 960, 1080 });
    assert(fitted.x == 100 && fitted.w == 960 && fitted.h == 540 && fitted.y == 270);

    // Pillarboxed
    fitted = fitRect(960, 1080, Rect{ 0, 0, 1920, 540 });
    assert(fitted.h == 540 && fitted.w == 480 && fitted.x == 720);

    int x, y;
    assert(mapToStream(Rect{ 100, 0, 960, 540 }, 1920, 1080, 580, 270, x, y));
    assert(x == 960 && y == 540);
    assert(!mapToStream(Rect{ 100, 0, 960, 540 }, 1920, 1080, 50, 270, x, y));
}

static void testProtocol()
{
    int sv[2];
    assert(socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, sv) == 0);

    // A plain message round-trips
    auto frame = makeMessage<FrameMsg>(MsgType::Frame);
    frame.generation = 3;
    frame.index = 2;
    frame.sequence = 99;
    assert(sendMessage(sv[0], &frame, sizeof(frame)));

    AnyMsg msg;
    int fds[kMaxBuffers];
    int fdCount = -1;
    assert(receiveMessage(sv[1], msg, fds, kMaxBuffers, fdCount) == 1);
    assert(fdCount == 0);
    assert((MsgType)msg.header.type == MsgType::Frame);
    assert(msg.frame.generation == 3 && msg.frame.index == 2 && msg.frame.sequence == 99);

    // Buffers carry descriptors, received close-on-exec
    int pipes[2][2];
    assert(pipe(pipes[0]) == 0 && pipe(pipes[1]) == 0);
    auto buffers = makeMessage<BuffersMsg>(MsgType::Buffers);
    buffers.count = 2;
    const int sent[2] = { pipes[0][0], pipes[1][0] };
    assert(sendMessage(sv[0], &buffers, sizeof(buffers), sent, 2));
    assert(receiveMessage(sv[1], msg, fds, kMaxBuffers, fdCount) == 1);
    assert(fdCount == 2);
    for (int i = 0; i < 2; i++) {
        assert(fcntl(fds[i], F_GETFD) & FD_CLOEXEC);
        struct stat a, b;
        assert(fstat(fds[i], &a) == 0 && fstat(sent[i], &b) == 0);
        assert(a.st_ino == b.st_ino);
        close(fds[i]);
    }

    // Descriptors on anything but Buffers are refused (and not leaked)
    auto status = makeMessage<StatusMsg>(MsgType::StatusReport);
    assert(sendMessage(sv[0], &status, sizeof(status), sent, 1));
    assert(receiveMessage(sv[1], msg, fds, kMaxBuffers, fdCount) == -1);
    assert(fdCount == 0);

    // More descriptors than the receiver accepts are refused too
    assert(sendMessage(sv[0], &buffers, sizeof(buffers), sent, 2));
    assert(receiveMessage(sv[1], msg, fds, 1, fdCount) == -1);

    // A size that does not match the type is malformed
    auto bogus = makeMessage<ReleaseMsg>(MsgType::Release);
    bogus.header.type = (uint32_t)MsgType::Buffers;
    assert(sendMessage(sv[0], &bogus, sizeof(bogus)));
    assert(receiveMessage(sv[1], msg, fds, kMaxBuffers, fdCount) == -1);

    // Unknown types are malformed
    auto unknown = makeMessage<QuitMsg>(MsgType::Quit);
    unknown.header.type = 12345;
    assert(sendMessage(sv[0], &unknown, sizeof(unknown)));
    assert(receiveMessage(sv[1], msg, fds, kMaxBuffers, fdCount) == -1);

    // Non-blocking reads report "no message" apart from errors
    fcntl(sv[1], F_SETFL, O_NONBLOCK);
    assert(receiveMessage(sv[1], msg, fds, kMaxBuffers, fdCount) == -2);

    // Orderly shutdown, and sending to a closed peer fails without SIGPIPE
    close(sv[0]);
    assert(receiveMessage(sv[1], msg, fds, kMaxBuffers, fdCount) == 0);
    assert(!sendMessage(sv[1], &frame, sizeof(frame)));

    close(sv[1]);
    for (auto& p : pipes) {
        close(p[0]);
        close(p[1]);
    }
}

int main()
{
    testSideRects();
    testStreamSize();
    testBandwidthShares();
    testFitRect();
    testProtocol();
    printf("split-screen: ok\n");
    return 0;
}
