// The other boards of a link over the radio, and the frames on their way to them. Up to three: a P's host plays with one, two or
// three friends, and every board of such a group has to hear every other one, as toys held together hear each other's infrared.
//
// Nothing in this file touches the radio. link.cpp gives it the four things it needs (LinkRadioOps), and the PC test
// (a PC test) drives the same code with a made-up radio that loses frames and acknowledgements.
//
// Frames: {A7, seq, up to 14 records}, one frame in flight at a time. It goes to every partner by itself (unicast), so the radio
// acknowledges and repeats it for each; the next frame leaves when all of them have it. A frame that arrived but whose
// acknowledgement was lost comes again with the same number, and the receiving side knows it by that number, kept per sender.
// With no partner yet the frame is broadcast, and nothing acknowledges it.
//
// The receive and sent callbacks run in the Wi-Fi task, everything else in the main task: LINK_PEERS_LOCK / _UNLOCK guard the table,
// and no radio call is made inside them.
#pragma once
#include <stdint.h>
#include <string.h>

#ifndef LINK_PEERS_LOCK
#define LINK_PEERS_LOCK()
#define LINK_PEERS_UNLOCK()
#endif

constexpr int LINK_MAX_PEERS = 3;
constexpr int LINK_RECORD_SIZE = 16;
constexpr int LINK_RECORDS_PER_FRAME = 14;
constexpr uint8_t LINK_FRAME_RECORDS = 0xA7;         // {A7, seq, records...}
constexpr uint32_t LINK_PEER_QUIET_MS = 8000;        // no frame or beacon for this long: that board is gone
constexpr uint32_t LINK_FRAME_TIMEOUT_MS = 100;      // no sent callback for this long: send the frame to that board again
constexpr int LINK_FAILED_FRAMES_BEFORE_FORGET = 8;  // frames in a row that a board did not acknowledge
constexpr int LINK_SEND_ERRORS_BEFORE_RESTART = 25;

struct LinkRadioOps {
  void *ctx;
  int (*send)(void *ctx, const uint8_t *mac, const uint8_t *data, int len);  // mac nullptr: broadcast. 0 = handed to the radio
  bool (*addPeer)(void *ctx, const uint8_t *mac);
  void (*delPeer)(void *ctx, const uint8_t *mac);
  void (*setFast)(void *ctx, const uint8_t *mac);  // a group of three or four: the quicker rate, see linkPeersAddNew
};

struct LinkPeers {
  enum Send : uint8_t { NOT_SENT, DUE, IN_FLIGHT, DELIVERED };
  struct Peer {
    uint8_t mac[6];
    bool used;          // heard: a beacon or a frame came from it
    bool added;         // the radio knows it as a partner of its own, so frames to it are acknowledged
    bool fast;
    bool silent;        // it stopped acknowledging: not a partner again until it is heard
    uint32_t heardMs;
    int lastSeqIn;      // the number of the last frame taken from it, -1 for none
    uint8_t failedRun;  // frames in a row it did not acknowledge
    Send send;          // where the frame in flight stands for this board
    uint32_t sentMs;
  } peer[LINK_MAX_PEERS];

  // the send queue: records in a ring that link.cpp owns
  uint8_t (*ring)[LINK_RECORD_SIZE];
  uint32_t ringSize, txWrite, txRead;
  uint8_t frameSeq, frameRecords;  // frameRecords 0: no frame in flight
  uint8_t frameKind;     // a frame's first byte; 0: LINK_FRAME_RECORDS
  bool partnersOnly;     // no partner: the records are dropped, not broadcast (the Meets / On: nothing of it reaches other games' boards)
  uint32_t unsent;       // records dropped that way

  uint32_t sendOk, sendFail, framesResent, sendErrors, sendErrorRun, forgotten;
  int lastSendError;
  bool restartDue;  // sends kept being refused: the radio wants a restart
};

static inline int linkPeersFind(const LinkPeers &p, const uint8_t *mac) {
  for (int i = 0; i < LINK_MAX_PEERS; i++)
    if (p.peer[i].used && memcmp(p.peer[i].mac, mac, 6) == 0)
      return i;
  return -1;
}

static inline int linkPeersCount(const LinkPeers &p, bool addedOnly) {
  int n = 0;
  for (int i = 0; i < LINK_MAX_PEERS; i++)
    n += p.peer[i].used && (p.peer[i].added || !addedOnly);
  return n;
}

// A beacon or a frame came from this board. Returns its place in the table, or -1: a fourth other board, which is left out.
// (Wi-Fi task.)
static inline int linkPeersHeard(LinkPeers &p, const uint8_t *mac, uint32_t ms) {
  LINK_PEERS_LOCK();
  int at = linkPeersFind(p, mac);
  if (at < 0) {
    for (int i = 0; i < LINK_MAX_PEERS && at < 0; i++)
      if (!p.peer[i].used)
        at = i;
    if (at >= 0) {
      LinkPeers::Peer &q = p.peer[at];
      memset(&q, 0, sizeof q);
      memcpy(q.mac, mac, 6);
      q.lastSeqIn = -1;
      q.used = true;
    }
  }
  if (at >= 0) {
    p.peer[at].heardMs = ms;
    p.peer[at].silent = false;
  }
  LINK_PEERS_UNLOCK();
  return at;
}

// A frame with this number came from this board: true when its records are new. (Wi-Fi task.)
static inline bool linkPeersTakeFrame(LinkPeers &p, const uint8_t *mac, uint8_t seq, uint32_t ms) {
  const int at = linkPeersHeard(p, mac, ms);
  if (at < 0)
    return false;
  bool fresh;
  LINK_PEERS_LOCK();
  fresh = p.peer[at].lastSeqIn != seq;
  p.peer[at].lastSeqIn = seq;
  LINK_PEERS_UNLOCK();
  return fresh;
}

// The radio's word on a frame that went to one board. (Wi-Fi task.)
static inline void linkPeersSent(LinkPeers &p, const uint8_t *mac, bool delivered) {
  LINK_PEERS_LOCK();
  const int at = linkPeersFind(p, mac);
  if (delivered)
    p.sendOk++;
  else
    p.sendFail++;
  if (at >= 0) {
    LinkPeers::Peer &q = p.peer[at];
    if (delivered) {
      q.failedRun = 0;
    } else if (q.failedRun < 255) {
      q.failedRun++;
    }
    if (q.send == LinkPeers::IN_FLIGHT) {
      q.send = delivered ? LinkPeers::DELIVERED : LinkPeers::DUE;  // not delivered: the same frame goes to it again
      if (!delivered)
        p.framesResent++;
    }
  }
  LINK_PEERS_UNLOCK();
}

static inline void linkPeersDropQueue(LinkPeers &p) {
  p.txRead = p.txWrite;
  p.frameRecords = 0;
}

// Radio off: nobody is known any more.
static inline void linkPeersReset(LinkPeers &p) {
  LINK_PEERS_LOCK();
  for (int i = 0; i < LINK_MAX_PEERS; i++)
    p.peer[i].used = false;
  linkPeersDropQueue(p);
  LINK_PEERS_UNLOCK();
}

// One record for the others. False: the queue is full (the others have been gone for long), the record is dropped.
static inline bool linkPeersQueue(LinkPeers &p, const uint8_t *record) {
  if (!p.ring || p.txWrite - p.txRead >= p.ringSize - LINK_RECORDS_PER_FRAME)
    return false;
  memcpy(p.ring[p.txWrite % p.ringSize], record, LINK_RECORD_SIZE);
  p.txWrite++;
  return true;
}

// Boards that were heard become partners of the radio. From the second one on, all of them get the quicker rate: every frame goes
// to each board by itself, so a group of four sends six times the frames of a pair, and at the radio's slowest rate, which it uses
// by default, the boards would mostly wait for each other. A pair stays as it always was. (Main task.)
static inline void linkPeersAddNew(LinkPeers &p, const LinkRadioOps &ops) {
  for (int i = 0; i < LINK_MAX_PEERS; i++) {
    uint8_t mac[6];
    LINK_PEERS_LOCK();
    const bool due = p.peer[i].used && !p.peer[i].added && !p.peer[i].silent;
    memcpy(mac, p.peer[i].mac, 6);
    LINK_PEERS_UNLOCK();
    if (!due || !ops.addPeer(ops.ctx, mac))
      continue;
    LINK_PEERS_LOCK();
    const int at = linkPeersFind(p, mac);
    if (at >= 0) {
      p.peer[at].added = true;
      p.peer[at].send = LinkPeers::NOT_SENT;  // the frame in flight left without it
    }
    LINK_PEERS_UNLOCK();
  }
  if (linkPeersCount(p, true) < 2)
    return;
  for (int i = 0; i < LINK_MAX_PEERS; i++) {
    uint8_t mac[6];
    LINK_PEERS_LOCK();
    const bool due = p.peer[i].used && p.peer[i].added && !p.peer[i].fast;
    memcpy(mac, p.peer[i].mac, 6);
    if (due)
      p.peer[i].fast = true;
    LINK_PEERS_UNLOCK();
    if (due && ops.setFast)
      ops.setFast(ops.ctx, mac);
  }
}

// A board that stopped acknowledging (it left, or is on another channel) is no partner of the radio until it is heard again:
// hammering it fills the radio's queue, and then nothing is sent for minutes. It keeps its place in the table, and with it the
// number of its last frame, so that a frame of its own that it repeats is not taken twice. A board that has been silent for long
// is taken off the table. With nobody left, what was queued is dropped. Returns how many went one way or the other. (Main task.)
//
// Signed, and the clock read by the caller before this call: a beacon that arrives during the call (Wi-Fi task) stamps a time
// later than `ms`, and an unsigned difference would wrap to 49 days and drop the board (2026-11-20).
static inline int linkPeersDropGone(LinkPeers &p, const LinkRadioOps &ops, uint32_t ms) {
  int gone = 0;
  for (int i = 0; i < LINK_MAX_PEERS; i++) {
    uint8_t mac[6];
    bool drop = false, wasAdded = false;
    LINK_PEERS_LOCK();
    LinkPeers::Peer &q = p.peer[i];
    if (q.used && (int32_t)(ms - q.heardMs) > (int32_t)LINK_PEER_QUIET_MS) {
      drop = true;
      wasAdded = q.added;
      memcpy(mac, q.mac, 6);
      q.used = false;
    } else if (q.used && q.added && q.failedRun >= LINK_FAILED_FRAMES_BEFORE_FORGET) {
      drop = wasAdded = true;
      memcpy(mac, q.mac, 6);
      q.added = q.fast = false;
      q.silent = true;
      q.failedRun = 0;
      p.forgotten++;
    }
    LINK_PEERS_UNLOCK();
    if (!drop)
      continue;
    gone++;
    if (wasAdded)
      ops.delPeer(ops.ctx, mac);
  }
  if (gone && linkPeersCount(p, false) == 0) {
    LINK_PEERS_LOCK();
    linkPeersDropQueue(p);
    LINK_PEERS_UNLOCK();
  }
  return gone;
}

// Moves the send queue along; called often. (Main task.)
static inline void linkPeersPump(LinkPeers &p, const LinkRadioOps &ops, uint32_t ms) {
  uint8_t to[LINK_MAX_PEERS][6];
  int toCount = 0;
  bool broadcast = false;

  LINK_PEERS_LOCK();
  if (p.frameRecords) {
    // the frame in flight: who still has to get it?
    bool waiting = false;
    for (int i = 0; i < LINK_MAX_PEERS; i++) {
      LinkPeers::Peer &q = p.peer[i];
      if (!q.used || !q.added)
        continue;
      if (q.send == LinkPeers::IN_FLIGHT && ms - q.sentMs > LINK_FRAME_TIMEOUT_MS) {
        q.send = LinkPeers::DUE;  // no callback: try again
        p.framesResent++;
      }
      waiting |= q.send == LinkPeers::IN_FLIGHT || q.send == LinkPeers::DUE;
    }
    if (!waiting) {  // everybody has it (or whoever had not is gone)
      p.txRead += p.frameRecords;
      p.frameRecords = 0;
      p.frameSeq++;
    }
  }
  if (!p.frameRecords && p.txWrite != p.txRead) {
    // the next frame, for every partner there is now
    const uint32_t queued = p.txWrite - p.txRead;
    p.frameRecords = (uint8_t)(queued < (uint32_t)LINK_RECORDS_PER_FRAME ? queued : (uint32_t)LINK_RECORDS_PER_FRAME);
    broadcast = true;
    for (int i = 0; i < LINK_MAX_PEERS; i++) {
      LinkPeers::Peer &q = p.peer[i];
      q.send = q.used && q.added ? LinkPeers::DUE : LinkPeers::NOT_SENT;
      broadcast &= q.send != LinkPeers::DUE;
    }
    if (broadcast && p.partnersOnly) {
      p.unsent += p.frameRecords;
      p.txRead += p.frameRecords;
      p.frameRecords = 0;
      broadcast = false;
    }
  }
  if (p.frameRecords && !broadcast)
    for (int i = 0; i < LINK_MAX_PEERS; i++)
      if (p.peer[i].used && p.peer[i].added && p.peer[i].send == LinkPeers::DUE)
        memcpy(to[toCount++], p.peer[i].mac, 6);
  const uint8_t records = p.frameRecords, seq = p.frameSeq;
  const uint32_t from = p.txRead;
  LINK_PEERS_UNLOCK();
  if (!records || (!broadcast && !toCount))
    return;

  uint8_t frame[2 + LINK_RECORD_SIZE * LINK_RECORDS_PER_FRAME];
  frame[0] = p.frameKind ? p.frameKind : LINK_FRAME_RECORDS;
  frame[1] = seq;
  for (int k = 0; k < records; k++)
    memcpy(frame + 2 + LINK_RECORD_SIZE * k, p.ring[(from + k) % p.ringSize], LINK_RECORD_SIZE);
  const int len = 2 + LINK_RECORD_SIZE * records;

  if (broadcast) {
    const int err = ops.send(ops.ctx, nullptr, frame, len);
    if (err == 0) {  // nothing acknowledges a broadcast: it counts as delivered
      p.sendErrorRun = 0;
      p.txRead += records;
      p.frameRecords = 0;
      p.frameSeq++;
      return;
    }
    p.frameRecords = 0;  // radio busy: the same records go out with the next call
    p.lastSendError = err;
    p.sendErrors++;
    if (++p.sendErrorRun >= (uint32_t)LINK_SEND_ERRORS_BEFORE_RESTART) {
      p.sendErrorRun = 0;
      p.restartDue = true;
    }
    return;
  }
  for (int k = 0; k < toCount; k++) {
    // Marked before the send: the sent callback can come before send() returns.
    LINK_PEERS_LOCK();
    int at = linkPeersFind(p, to[k]);
    if (at >= 0) {
      p.peer[at].send = LinkPeers::IN_FLIGHT;
      p.peer[at].sentMs = ms;
    }
    LINK_PEERS_UNLOCK();
    if (at < 0)
      continue;
    const int err = ops.send(ops.ctx, to[k], frame, len);
    if (err == 0) {
      p.sendErrorRun = 0;
      continue;
    }
    // Queue busy or the partner entry gone: try again with the next call. A long run of these means the radio is stuck.
    LINK_PEERS_LOCK();
    at = linkPeersFind(p, to[k]);
    if (at >= 0 && p.peer[at].send == LinkPeers::IN_FLIGHT)
      p.peer[at].send = LinkPeers::DUE;
    LINK_PEERS_UNLOCK();
    p.lastSendError = err;
    p.sendErrors++;
    if (++p.sendErrorRun >= (uint32_t)LINK_SEND_ERRORS_BEFORE_RESTART) {
      p.sendErrorRun = 0;
      p.restartDue = true;
    }
  }
}
