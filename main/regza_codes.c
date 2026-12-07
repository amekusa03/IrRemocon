/*
 * regza_codes.c
 * REGZA リモコンコード管理
 */

#include "regza_codes.h"
#include <string.h>
#include <stdbool.h>

/* コマンド名→コードのマッピングテーブル */
typedef struct {
    const char *name;
    uint8_t     cmd;
} cmd_entry_t;

static const cmd_entry_t s_cmd_table[] = {
    { "power",     REGZA_CMD_POWER     },
    { "vol_up",    REGZA_CMD_VOL_UP    },
    { "vol_down",  REGZA_CMD_VOL_DOWN  },
    { "mute",      REGZA_CMD_MUTE      },
    { "ch_up",     REGZA_CMD_CH_UP     },
    { "ch_down",   REGZA_CMD_CH_DOWN   },
    { "input",     REGZA_CMD_INPUT     },
    { "home",      REGZA_CMD_HOME      },
    { "menu",      REGZA_CMD_MENU      },
    { "up",        REGZA_CMD_UP        },
    { "down",      REGZA_CMD_DOWN      },
    { "left",      REGZA_CMD_LEFT      },
    { "right",     REGZA_CMD_RIGHT     },
    { "enter",     REGZA_CMD_ENTER     },
    { "back",      REGZA_CMD_BACK      },
    { "ch1",       REGZA_CMD_CH1       },
    { "ch2",       REGZA_CMD_CH2       },
    { "ch3",       REGZA_CMD_CH3       },
    { "ch4",       REGZA_CMD_CH4       },
    { "ch5",       REGZA_CMD_CH5       },
    { "ch6",       REGZA_CMD_CH6       },
    { "ch7",       REGZA_CMD_CH7       },
    { "ch8",       REGZA_CMD_CH8       },
    { "ch9",       REGZA_CMD_CH9       },
    { "ch0",       REGZA_CMD_CH0       },
    { "sleep",     REGZA_CMD_SLEEP     },
    { "zoom",      REGZA_CMD_ZOOM      },
    { "info",      REGZA_CMD_INFO      },
    { "epg",       REGZA_CMD_EPG       },
};

bool regza_find_command(const char *name, uint8_t *cmd)
{
    if (!name || !cmd) return false;
    size_t n = sizeof(s_cmd_table) / sizeof(s_cmd_table[0]);
    for (size_t i = 0; i < n; i++) {
        if (strcmp(s_cmd_table[i].name, name) == 0) {
            *cmd = s_cmd_table[i].cmd;
            return true;
        }
    }
    return false;
}
