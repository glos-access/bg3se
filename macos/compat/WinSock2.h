#pragma once
#include <windows.h>
#include <arpa/inet.h>
#include <cerrno>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
using SOCKET = int;
#define INVALID_SOCKET (-1)
#define WSAECONNRESET ECONNRESET
#define MAKEWORD(a, b) 0
struct WSADATA {};
inline int WSAStartup(int, WSADATA*) { return 0; }
inline int WSAGetLastError() { return errno; }
inline int closesocket(SOCKET s) { return close(s); }
