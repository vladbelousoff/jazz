#pragma once

#include <stdbool.h>

#include "jz_util.h"

#define jz_list_for_each(position, head)                                       \
  for (position = (head)->next; position != (head); position = position->next)

#define jz_list_for_each_safe(position, safe, head)                        \
  for (position = (head)->next, safe = position->next; position != (head); \
       position = safe, safe = position->next)

typedef struct jz_list_entry
{
  struct jz_list_entry* prev;
  struct jz_list_entry* next;
} jz_list_entry;

typedef struct jz_list_entry jz_list_head;

static inline void
jz_list_init(jz_list_head* head)
{
  head->prev = head;
  head->next = head;
}

static inline bool
jz_list_is_empty(const jz_list_head* head)
{
  return head->next == head;
}

static inline void
jz__list_insert(jz_list_entry* entry,
                jz_list_entry* prev,
                jz_list_entry* next)
{
  next->prev = entry;
  entry->next = next;
  entry->prev = prev;
  prev->next = entry;
}

static inline void
jz_list_add_head(jz_list_head* head,
                 jz_list_entry* entry)
{
  jz__list_insert(entry, head, head->next);
}

static inline void
jz_list_add_tail(jz_list_head* head,
                 jz_list_entry* entry)
{
  jz__list_insert(entry, head->prev, head);
}

static inline void
jz__list_remove(jz_list_entry* prev,
                jz_list_entry* next)
{
  next->prev = prev;
  prev->next = next;
}

static inline void
jz_list_remove(jz_list_entry* entry)
{
  jz__list_remove(entry->prev, entry->next);
}
