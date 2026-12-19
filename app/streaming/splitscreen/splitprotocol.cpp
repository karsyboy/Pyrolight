#include "splitprotocol.h"

#include <cerrno>
#include <cstring>

#include <sys/socket.h>
#include <unistd.h>

namespace SplitScreen {

size_t messageSize(MsgType type)
{
    switch (type) {
    case MsgType::Hello: return sizeof(HelloMsg);
    case MsgType::StatusReport: return sizeof(StatusMsg);
    case MsgType::Buffers: return sizeof(BuffersMsg);
    case MsgType::Frame: return sizeof(FrameMsg);
    case MsgType::Release: return sizeof(ReleaseMsg);
    case MsgType::Input: return sizeof(InputMsg);
    case MsgType::WindowState: return sizeof(WindowStateMsg);
    case MsgType::Capture: return sizeof(CaptureMsg);
    case MsgType::Quit: return sizeof(QuitMsg);
    }
    return 0;
}

bool sendMessage(int fd, const void* msg, size_t size, const int* fds, int fdCount)
{
    if (fd < 0 || fdCount < 0 || fdCount > kMaxBuffers) {
        return false;
    }

    iovec iov;
    iov.iov_base = const_cast<void*>(msg);
    iov.iov_len = size;

    msghdr hdr = {};
    hdr.msg_iov = &iov;
    hdr.msg_iovlen = 1;

    alignas(cmsghdr) char control[CMSG_SPACE(sizeof(int) * kMaxBuffers)];
    if (fdCount > 0) {
        memset(control, 0, sizeof(control));
        hdr.msg_control = control;
        hdr.msg_controllen = CMSG_SPACE(sizeof(int) * fdCount);
        cmsghdr* cmsg = CMSG_FIRSTHDR(&hdr);
        cmsg->cmsg_level = SOL_SOCKET;
        cmsg->cmsg_type = SCM_RIGHTS;
        cmsg->cmsg_len = CMSG_LEN(sizeof(int) * fdCount);
        memcpy(CMSG_DATA(cmsg), fds, sizeof(int) * fdCount);
    }

    for (;;) {
        ssize_t sent = sendmsg(fd, &hdr, MSG_NOSIGNAL);
        if (sent == (ssize_t)size) {
            return true;
        }
        if (sent < 0 && errno == EINTR) {
            continue;
        }
        return false;
    }
}

int receiveMessage(int fd, AnyMsg& msg, int* fds, int maxFds, int& fdCount)
{
    fdCount = 0;

    iovec iov;
    iov.iov_base = &msg;
    iov.iov_len = sizeof(msg);

    alignas(cmsghdr) char control[CMSG_SPACE(sizeof(int) * kMaxBuffers)];
    msghdr hdr = {};
    hdr.msg_iov = &iov;
    hdr.msg_iovlen = 1;
    hdr.msg_control = control;
    hdr.msg_controllen = sizeof(control);

    ssize_t received;
    do {
        received = recvmsg(fd, &hdr, MSG_CMSG_CLOEXEC);
    } while (received < 0 && errno == EINTR);

    if (received == 0) {
        return 0;
    }
    if (received < 0) {
        return (errno == EAGAIN || errno == EWOULDBLOCK) ? -2 : -1;
    }

    // Collect descriptors first so a malformed message never leaks them
    int received_fds[kMaxBuffers];
    int receivedCount = 0;
    for (cmsghdr* cmsg = CMSG_FIRSTHDR(&hdr); cmsg != nullptr; cmsg = CMSG_NXTHDR(&hdr, cmsg)) {
        if (cmsg->cmsg_level != SOL_SOCKET || cmsg->cmsg_type != SCM_RIGHTS) {
            continue;
        }
        int count = (int)((cmsg->cmsg_len - CMSG_LEN(0)) / sizeof(int));
        int* data = (int*)CMSG_DATA(cmsg);
        for (int i = 0; i < count; i++) {
            if (receivedCount < kMaxBuffers) {
                received_fds[receivedCount++] = data[i];
            }
            else {
                close(data[i]);
            }
        }
    }

    const bool truncated = (hdr.msg_flags & (MSG_TRUNC | MSG_CTRUNC)) != 0;
    const bool valid = !truncated &&
            (size_t)received >= sizeof(MsgHeader) &&
            msg.header.size == (uint32_t)received &&
            messageSize((MsgType)msg.header.type) == (size_t)received &&
            receivedCount <= maxFds &&
            (receivedCount == 0 || (MsgType)msg.header.type == MsgType::Buffers);
    if (!valid) {
        for (int i = 0; i < receivedCount; i++) {
            close(received_fds[i]);
        }
        return -1;
    }

    for (int i = 0; i < receivedCount; i++) {
        fds[i] = received_fds[i];
    }
    fdCount = receivedCount;
    return 1;
}

}
