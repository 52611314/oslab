#ifndef LAB6_LOG_H
#define LAB6_LOG_H
#include "course_sid.h"
#include "param.h"

#define LOG_PIN_CAP ((LAB6_BUF_SLOTS - 3 < LAB6_LOG_BLOCKS) ? (LAB6_BUF_SLOTS - 3) : LAB6_LOG_BLOCKS)
#define OP_MAX_BLOCKS ((LOG_PIN_CAP < MAXOPBLOCKS) ? LOG_PIN_CAP : MAXOPBLOCKS)
#endif
