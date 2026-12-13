# IPv4 networking on SINO

Implemented in `src32/net.c`: a NetDevice transmit/poll/statistics interface, a bounded queue of complete IPv4 packets, IPv4 header/checksum/fragment/bounds validation, ICMP echo, connected and addressed UDP, and a small TCP state machine. Socket handles are typed process-local objects and are reclaimed when processes exit. No device DMA or kernel address is exposed to applications.

TCP implements SYN/SYN-ACK/ACK, accept, ordered byte-stream receive, duplicate suppression, checksums including pseudoheader, 512-byte MSS, a 1024-byte receive window, bounded send/receive buffers, stop-and-wait transmission, window reopening, fixed RTO with five retries, FIN and half-close handling. A sender's pending data is acknowledged before FIN is emitted. This is a deliberately limited TCP implementation, not an Internet-ready RFC-complete TCP stack: congestion control, negotiated arbitrary MSS, SACK, timestamp/window scaling, IP fragments/options, TIME_WAIT hardening and robust hostile-peer handling remain TODO.

User ABI: socket, bind, listen, connect, accept, send/recv, sendto/recvfrom, close, readiness polling, single-descriptor timed select and statistics. Calls are nonblocking (S_AGAIN); user runtime implements timed waits with Yield. Network access defaults to S_DENIED. The trusted boot network test and the writable desktop shell receive CAP_NETWORK explicitly. Shell child processes do not inherit it.

`user/netlib.c` implements bounded DNS A query/response parsing and an HTTP/1.0 GET helper using socket APIs. `tests/guest/nettest.c` runs a real user-thread DNS responder and HTTP server against these clients. DNS compression pointers and record sizes are checked; the resolver does not implement recursive resolution or DNSSEC. HTTP has bounded response storage and no TLS, redirects, chunked transfer or downloads/execution. The network test uses a loopback endpoint. The desktop shell can also query the configured DNS server.

Run `nettest` in the SINO terminal. QA: `node tests/host/test-network.js`; kernel SELFTEST additionally injects malformed packets, a lost SYN, a lost data ACK, duplicate data, exhausted/reopened receive windows and verifies resource reclamation. Timeout tests leave a port unserved and observe real retransmissions. They do not use host networking as a substitute for guest protocols.

The development and release launchers attach an emulated Intel E1000 NIC to QEMU user-mode NAT without a network boot ROM. The driver uses supervisor-only MMIO and bounded RX/TX descriptor rings. IPv4 packets outside the local subnet use ARP to resolve the configured gateway. DHCP is the default. The client accepts an IPv4 lease, subnet mask, gateway and DNS, retries failed acquisition, and rebinds before expiry. The static QEMU example addresses in `disk32/NET.CFG` are guest `10.0.2.15/24`, gateway `10.0.2.2` and DNS `10.0.2.3`. Set `MODE=STATIC` in this file and rebuild the ISO to use a fixed address. If the NIC is absent or unusable, loopback stays available.

Open SI-SHELL with F2. Use `ipconfig` for the interface status and IP configuration, `ping 10.0.2.2` for the NAT gateway, and `nslookup example.com` for an IPv4 DNS query. With QEMU user-mode NAT, use the gateway for ICMP testing because public ICMP depends on the host.

Settings → Network shows live link status and the active IPv4 configuration. The shell command `tcpcheck host port` opens and closes a TCP connection. IPv6, TLS and a socket permission UI are pending. Bridged networking and physical NICs require separate validation.

Primary specifications used as references, not imported code: [IPv4 RFC 791](https://www.rfc-editor.org/rfc/rfc791), [ICMP RFC 792](https://www.rfc-editor.org/rfc/rfc792), [UDP RFC 768](https://www.rfc-editor.org/rfc/rfc768), [TCP RFC 9293](https://www.rfc-editor.org/rfc/rfc9293), [DNS RFC 1035](https://www.rfc-editor.org/rfc/rfc1035).

## Native network applications

Open Files (F1) → Applications → SINO Browser or LAN Chat. From the writable terminal (F2) use run /boot/browser.snx or run /boot/chat.snx. The browser and chat use a network-only grant in compatibility mode. LAN Share uses the network and home-directory grants from its read-only boot path. The applications do not save messages, credentials or history to disk.

The browser accepts host[:port][/path] and HTTP or HTTPS URLs. A bare address uses HTTP. Enter loads the address, clicking the field selects it for replacement, Back revisits an address, and the wheel or page buttons scroll. A worker handles DNS and HTTP. A basic text renderer handles UTF-8, links, simple block tags and a few entities. Redirects require a click. Limits include 191 address bytes, 49151 response bytes, 450 lines and 64 links. No JavaScript, CSS, images, forms, cookies or downloads.

LAN Chat listens on UDP 41731 while open. Both peers need distinct private IPv4 addresses on the same subnet and an E1000 adapter. Type the other IP, press Enter, type up to 60 UTF-8 bytes and press Enter again. Click an incoming line to reply. Only the latest ten lines are retained. ACK means the receiving client accepted a datagram, not that a human read it. Delivery can fail and retries can create duplicates after a restart. No authentication or encryption. Use only on trusted networks.

Two normal QEMU user-mode NAT instances are isolated. From Source Code, run node tools/lan-pair.js <path-to-SINO.iso> to start two isolated guests with 10.0.2.11 and 10.0.2.12. This uses current disk32/NET.CFG as the template and private optical copies. The link has no Internet access. LAN-1.img and LAN-2.img beside the ISO provide independent persistent user disks. Set SINO_QEMU_DIR for a non-default QEMU installation.

Opt-in transport regression with SINO_ISO set to a matching development build: node tests/host/test-netapps.js. The browser visits a loopback-only host HTTP fixture through QEMU NAT. The chat check exchanges messages in both directions over a private virtual Ethernet segment. The share check confirms a multi-block transfer and compares the exact received bytes on the second virtual disk.

## LAN Share

On both machines open Applications → LAN Share. Enter the receiver IP on the sender. Click the path field or press Tab to replace the example path with an absolute file path. Send with Enter. On the receiver check the source IP, display name and byte count, then click Accept or press Ctrl+Y. Esc cancels. The receiver creates a new /home/user/Documents/LAN-<number>.bin using an exclusive atomic save. Rename it manually after verification. A writable SINO data disk is required.

The custom UDP 41732 protocol sends a user-selected file (1 to 1048576 bytes) in 480-byte blocks with stop-and-wait retries and CRC32. It does not expose directories, accept remote paths or launch received files. It provides no authentication or encryption. Use only on a trusted private subnet. A timeout can also mean the final acknowledgement was lost.

### Browser TLS

The read-only browser SNX uses ABI 2 with a 128 KiB boot-only loader ceiling. Its BearSSL client uses TLS 1.2 with ECDHE, RSA or ECDSA signatures and AES-128-GCM or ChaCha20-Poly1305. The browser passes the DNS name for SNI and certificate validation. Use an explicit https:// URL. A rejected chain, unavailable entropy or missing clock stops the request without HTTP fallback. No IP SAN support, revocation checking, TLS 1.3 or background CA updates. Unverified system time, modified boot media and untrusted hypervisors are outside the trust model. The response buffer may truncate pages at 49151 bytes.

Use a UTC RTC and a CPU exposing RDRAND. The primary QEMU launcher selects qemu32,+rdrand and base=utc. The desktop clock therefore shows UTC in that launcher. Private QA uses Python cryptography to generate ephemeral keys, writes a CA and DNS overrides only into a private copy, and tests success, invalid hostname, expired, unknown root, RSA with ChaCha20 and missing entropy. Run node tests/host/test-netapps.js https with SINO_ISO and SINO_PYTHON configured.

TLSROOTS.BIN is a sequence of unsigned little-endian 16-bit lengths and DER certificates selected from Node's bundled root list. It includes ISRG Root X1/X2, GTS Root R1/R3/R4, DigiCert Global Root G2/G3 and Amazon Root CA 1. HOSTS.CFG supports one hostname and IPv4 address per line separated by one space. It does not bypass hostname validation.
