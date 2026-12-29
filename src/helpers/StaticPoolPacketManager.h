#pragma once

#include <Dispatcher.h>
#include "IdleDeadline.h"

class PacketQueue {
  mesh::Packet** _table;
  uint8_t* _pri_table;
  uint32_t* _schedule_table;
  int _size, _num;

public:
  PacketQueue(int max_entries);
  mesh::Packet* get(uint32_t now);
  bool add(mesh::Packet* packet, uint8_t priority, uint32_t scheduled_for);
  int count() const { return _num; }
  int countBefore(uint32_t now) const;
  void includeDeadlines(IdleDeadline& idle) const {
    for (int i = 0; i < _num; ++i) idle.include(_schedule_table[i]);
  }
  mesh::Packet* itemAt(int i) const {
    if (i < 0 || i >= _num) return NULL;
    return _table[i];
  }
  mesh::Packet* removeByIdx(int i);
};

class StaticPoolPacketManager : public mesh::PacketManager {
  PacketQueue unused, send_queue, rx_queue;

public:
  StaticPoolPacketManager(int pool_size);
  void includeDeadlines(IdleDeadline& idle, uint32_t nextTx) const {
    // An overdue packet cannot be sent during CAD or airtime backoff.
    IdleDeadline tx = idle;
    send_queue.includeDeadlines(tx);
    if ((int32_t)(nextTx - idle.now) > (int32_t)tx.remaining) idle.include(nextTx);
    else idle.remaining = tx.remaining;
    rx_queue.includeDeadlines(idle);
  }

  mesh::Packet* allocNew() override;
  void free(mesh::Packet* packet) override;
  void queueOutbound(mesh::Packet* packet, uint8_t priority, uint32_t scheduled_for) override;
  mesh::Packet* getNextOutbound(uint32_t now) override;
  int getOutboundCount(uint32_t now) const override;
  int getOutboundTotal() const override;
  int getFreeCount() const override;
  mesh::Packet* getOutboundByIdx(int i) override;
  mesh::Packet* removeOutboundByIdx(int i) override;
  void queueInbound(mesh::Packet* packet, uint32_t scheduled_for) override;
  mesh::Packet* getNextInbound(uint32_t now) override;

  // PowerSaving variant
  int getInboundTotal() const override { return rx_queue.count(); }
};