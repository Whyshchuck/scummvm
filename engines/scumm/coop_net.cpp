/* ScummVM - Graphic Adventure Engine
 *
 * ScummVM is the legal property of its developers, whose names
 * are too numerous to list here. Please refer to the COPYRIGHT
 * file distributed with this source distribution.
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 *
 */

// The link between two copies of the game playing in one world: a plain TCP
// connection on this machine. Kept apart from the engine so that the system's
// socket headers never meet ScummVM's.

#define FORBIDDEN_SYMBOL_ALLOW_ALL

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
typedef SOCKET CoopSocket;
#define COOP_BAD INVALID_SOCKET
#define coopClose closesocket
static bool coopWouldBlock() { int e = WSAGetLastError(); return e == WSAEWOULDBLOCK || e == WSAEINPROGRESS || e == WSAEALREADY; }
static void coopNonBlocking(CoopSocket s) { u_long on = 1; ioctlsocket(s, FIONBIO, &on); }
#else
#include <sys/types.h>
#include <sys/socket.h>
#include <sys/select.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
typedef int CoopSocket;
#define COOP_BAD (-1)
#define coopClose close
static bool coopWouldBlock() { return errno == EWOULDBLOCK || errno == EAGAIN || errno == EINPROGRESS || errno == EALREADY; }
static void coopNonBlocking(CoopSocket s) { fcntl(s, F_SETFL, fcntl(s, F_GETFL, 0) | O_NONBLOCK); }
#endif

#include <string.h>
#include <stdlib.h>

#include "scumm/coop_net.h"

namespace Scumm {

static bool g_coop_host = false;
static int g_coop_port = 0;
static CoopSocket g_coop_listen = COOP_BAD;
static CoopSocket g_coop_peer = COOP_BAD;
static bool g_coop_connecting = false;
static bool g_coop_connected = false;
static int g_coop_wait = 0;

static void coopAddr(sockaddr_in &a) {
	memset(&a, 0, sizeof(a));
	a.sin_family = AF_INET;
	a.sin_port = htons((unsigned short)g_coop_port);
	a.sin_addr.s_addr = htonl(0x7F000001);
}

static void coopDrop() {
	if (g_coop_peer != COOP_BAD)
		coopClose(g_coop_peer);
	g_coop_peer = COOP_BAD;
	g_coop_connected = false;
	g_coop_connecting = false;
}

const char *coopNetSetting(const char *name) {
	return getenv(name);
}

bool coopNetInit(bool host, int port) {
#ifdef _WIN32
	WSADATA wsa;
	if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0)
		return false;
#endif
	g_coop_host = host;
	g_coop_port = port;
	if (host) {
		g_coop_listen = socket(AF_INET, SOCK_STREAM, 0);
		if (g_coop_listen == COOP_BAD)
			return false;
		int on = 1;
		setsockopt(g_coop_listen, SOL_SOCKET, SO_REUSEADDR, (const char *)&on, sizeof(on));
		sockaddr_in a;
		coopAddr(a);
		if (bind(g_coop_listen, (sockaddr *)&a, sizeof(a)) != 0 || listen(g_coop_listen, 1) != 0) {
			coopClose(g_coop_listen);
			g_coop_listen = COOP_BAD;
			return false;
		}
		coopNonBlocking(g_coop_listen);
	}
	return true;
}

// Returns true once, when the other copy has just been reached.
bool coopNetPoll() {
	if (g_coop_connected)
		return false;

	if (g_coop_host) {
		if (g_coop_listen == COOP_BAD)
			return false;
		CoopSocket s = accept(g_coop_listen, nullptr, nullptr);
		if (s == COOP_BAD)
			return false;
		g_coop_peer = s;
	} else {
		if (!g_coop_connecting) {
			// Try again about once a second.
			if (g_coop_wait > 0) {
				g_coop_wait--;
				return false;
			}
			g_coop_wait = 15;
			g_coop_peer = socket(AF_INET, SOCK_STREAM, 0);
			if (g_coop_peer == COOP_BAD)
				return false;
			coopNonBlocking(g_coop_peer);
			sockaddr_in a;
			coopAddr(a);
			if (connect(g_coop_peer, (sockaddr *)&a, sizeof(a)) != 0 && !coopWouldBlock()) {
				coopDrop();
				return false;
			}
			g_coop_connecting = true;
		}
		fd_set wr, ex;
		FD_ZERO(&wr);
		FD_ZERO(&ex);
		FD_SET(g_coop_peer, &wr);
		FD_SET(g_coop_peer, &ex);
		timeval tv = { 0, 0 };
		if (select((int)g_coop_peer + 1, nullptr, &wr, &ex, &tv) <= 0)
			return false;
		if (FD_ISSET(g_coop_peer, &ex)) {
			coopDrop();
			return false;
		}
		int err = 0;
		socklen_t len = sizeof(err);
		getsockopt(g_coop_peer, SOL_SOCKET, SO_ERROR, (char *)&err, &len);
		if (err != 0) {
			coopDrop();
			return false;
		}
		g_coop_connecting = false;
	}

	coopNonBlocking(g_coop_peer);
	int on = 1;
	setsockopt(g_coop_peer, IPPROTO_TCP, TCP_NODELAY, (const char *)&on, sizeof(on));
	g_coop_connected = true;
	return true;
}

bool coopNetConnected() {
	return g_coop_connected;
}

int coopNetRecv(unsigned char *buf, int max) {
	if (!g_coop_connected)
		return 0;
	int n = recv(g_coop_peer, (char *)buf, max, 0);
	if (n > 0)
		return n;
	if (n == 0 || !coopWouldBlock())
		coopDrop();
	return 0;
}

void coopNetSend(const unsigned char *buf, int len) {
	while (g_coop_connected && len > 0) {
		int n = send(g_coop_peer, (const char *)buf, len, 0);
		if (n > 0) {
			buf += n;
			len -= n;
			continue;
		}
		if (!coopWouldBlock()) {
			coopDrop();
			return;
		}
		// The other side is busy: wait until there is room again.
		fd_set wr;
		FD_ZERO(&wr);
		FD_SET(g_coop_peer, &wr);
		timeval tv = { 2, 0 };
		if (select((int)g_coop_peer + 1, nullptr, &wr, nullptr, &tv) <= 0) {
			coopDrop();
			return;
		}
	}
}

} // End of namespace Scumm
