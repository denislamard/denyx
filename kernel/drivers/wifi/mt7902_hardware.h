// kernel/drivers/wifi/mt7902_hardware.h : les registres de la carte Wi-Fi MediaTek MT7902
//
// MediaTek ne publie pas de documentation pour cette carte : la référence est son
// pilote pour Linux, « mt76 » (dossier drivers/net/wireless/mediatek/mt76, la MT7902
// y est gérée par mt7921 depuis Linux 7.1). Les numéros de registres, les bits et la
// forme des structures de ce fichier en viennent (mt792x_regs.h, mt7921/regs.h,
// mt7921/pci.c, dma.h, mt76_connac_mcu.h, mt76_connac2_mac.h), sous les noms de
// MediaTek abrégés, pour pouvoir s'y reporter. Ces fichiers sont publiés sous la
// licence BSD-3-Clause-Clear, qui demande de garder la mention ci-dessous.
//
//   Copyright (C) 2016 Felix Fietkau <nbd@nbd.name>
//   Copyright (C) 2019 Lorenzo Bianconi <lorenzo.bianconi83@gmail.com>
//   Copyright (C) 2020-2023 MediaTek Inc.
//   All rights reserved.
//
//   Redistribution and use in source and binary forms, with or without
//   modification, are permitted (subject to the limitations in the disclaimer
//   below) provided that the following conditions are met:
//
//   * Redistributions of source code must retain the above copyright notice,
//     this list of conditions and the following disclaimer.
//   * Redistributions in binary form must reproduce the above copyright notice,
//     this list of conditions and the following disclaimer in the documentation
//     and/or other materials provided with the distribution.
//   * Neither the name of the copyright holder nor the names of its contributors
//     may be used to endorse or promote products derived from this software
//     without specific prior written permission.
//
//   NO EXPRESS OR IMPLIED LICENSES TO ANY PARTY'S PATENT RIGHTS ARE GRANTED BY
//   THIS LICENSE. THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND
//   CONTRIBUTORS "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
//   LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A
//   PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR
//   CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL,
//   EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO,
//   PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR
//   BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER
//   IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
//   ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
//   POSSIBILITY OF SUCH DAMAGE.
#ifndef MT7902_HARDWARE_H
#define MT7902_HARDWARE_H

#include <stdint.h>

// ── Les adresses ──
// La puce a son propre espace d'adresses, sur 32 bits, bien plus grand que la
// fenêtre de 1 Mo que le PCI nous ouvre (le BAR 0). Trois cas :
//
//   adresse < 0x100000      c'est déjà une position dans la fenêtre
//   une zone connue         MediaTek a câblé un morceau de la fenêtre dessus :
//                           voir struct window_zone, dans mt7902.c
//   le reste                on règle un registre de la fenêtre (REMAP_L1) sur les
//                           16 bits du haut de l'adresse, et les 64 Ko voulus
//                           apparaissent à la position REMAP_L1_WINDOW
#define WINDOW_SIZE             0x100000

#define REMAP_L1                0xFE24C         // MT_HIF_REMAP_L1
#define REMAP_L1_BASE_MASK      0x0000FFFFu
#define REMAP_L1_WINDOW         0x40000         // MT_HIF_REMAP_BASE_L1

// ── Qui tient la carte : le pilote ou son firmware ──
#define CONN_ON_LPCTL           0x7C060010      // MT_CONN_ON_LPCTL
#define LPCTL_SET_OWN           (1u << 0)       //   écrire : rendre la carte au firmware
#define LPCTL_CLR_OWN           (1u << 1)       //   écrire : la prendre
#define LPCTL_OWN_SYNC          (1u << 2)       //   lire : 1 = elle est au firmware

#define TOP_LPCR_HOST_BAND0     0x18060010      // MT_TOP_LPCR_HOST_BAND0
#define LPCR_FW_OWN             (1u << 0)
#define LPCR_DRV_OWN            (1u << 1)

// ── Où en est le programme de la carte ──
#define CONN_ON_MISC            0x7C0600F0      // MT_CONN_ON_MISC
#define MISC_FW_STATE           0x7u            //   bits 0 à 2
#define MISC_FW_PWR_ON          0x1u            //   son programme en ROM attend le firmware
#define MISC_FW_N9_RDY          0x3u            //   bits 0 et 1 : le firmware tourne

// ── Qui elle est ──
#define HW_CHIPID               0x70010200      // 0x7902
#define HW_REV                  0x70010204      // (8 bits) la révision

// ── La remise à zéro de la partie Wi-Fi ──
#define WFSYS_SW_RST            0x18000140
#define WFSYS_SW_RST_B          (1u << 0)       //   0 = en remise à zéro
#define WFSYS_SW_INIT_DONE      (1u << 4)       //   elle est repartie

// Le firmware lira ce mot au démarrage : 0 = fonctionnement normal
#define SWDEF_MODE              0x0041F23C      // MT_SWDEF_MODE

// ── La partie PCI Express de la carte ──
#define PCIE_MAC_INT_ENABLE     0x10188         // laisser sortir ses interruptions
#define PCIE_MAC_PM             0x10194
#define PCIE_MAC_PM_L0S_DIS     (1u << 8)       //   pas d'économie d'énergie « L0s »

// ── Le MAC : la partie de la carte qui reçoit et émet les trames ──
// Linux les règle une fois le firmware lancé (mt7921_mac_init). Presque tous
// existent en double : la carte peut avoir deux radios (« bandes » 0 et 1).
#define MDP_DCR0                0x820CD000      // MT_MDP_DCR0
#define MDP_DCR0_DAMSDU_EN      (1u << 15)      //   la carte découpe les trames groupées
#define MDP_DCR0_RX_HDR_TRANS_EN (1u << 19)     //   et donne aux données un en-tête Ethernet
#define MDP_DCR1                0x820CD004
#define MAX_RX_LEN_MASK         0x0000FFF8u     //   bits 3 à 15 : taille maximale reçue
#define MAX_RX_LEN(n)           ((uint32_t)(n) << 3)

#define WTBL_UPDATE             0x820D4230      // la table des correspondants
#define WTBL_UPDATE_INDEX_MASK  0x000003FFu
#define WTBL_UPDATE_ADM_COUNT_CLEAR (1u << 12)
#define WTBL_UPDATE_BUSY        (1u << 31)
#define WTBL_SIZE               20              // MT792x_WTBL_SIZE
#define WTBL_RESERVED           (WTBL_SIZE - 1) // la case de notre propre interface

#define TMAC_CTCR0(band)        (((band) ? 0x820F4000 : 0x820E4000) + 0x0F4)
#define TMAC_CTCR0_REFTIME_MASK 0x0000003Fu
#define TMAC_CTCR0_INS_DDLMT_EN (1u << 17)
#define TMAC_CTCR0_INS_DDLMT_VHT_SMPDU_EN (1u << 18)
#define RMAC_MIB_TIME0(band)    (((band) ? 0x820F5000 : 0x820E5000) + 0x3C4)
#define RMAC_MIB_AIRTIME0(band) (((band) ? 0x820F5000 : 0x820E5000) + 0x380)
#define RMAC_MIB_RXTIME_EN      (1u << 30)
#define MIB_SCR1(band)          (((band) ? 0x820FD000 : 0x820ED000) + 0x004)
#define MIB_TXDUR_EN            (1u << 8)
#define MIB_RXDUR_EN            (1u << 9)
#define DMA_DCR0(band)          (((band) ? 0x820F7000 : 0x820E7000) + 0x000)
#define DMA_DCR0_RXD_G5_EN      (1u << 23)
#define WTBLOFF_RSCR(band)      (((band) ? 0x820F9000 : 0x820E9000) + 0x008)
#define WTBLOFF_RSCR_RCPI_MODE  (3u << 30)
#define WTBLOFF_RSCR_RCPI_PARAM(n) ((uint32_t)(n) << 24)    // bits 24 et 25

// ── WFDMA : les anneaux par lesquels on échange avec la carte ──
#define WFDMA0(offset)          (0xD4000 + (offset))

#define WFDMA0_RST              WFDMA0(0x100)
#define RST_LOGIC_RST           (1u << 4)
#define RST_DMASHDL_ALL_RST     (1u << 5)

#define MCU_CMD                 WFDMA0(0x1F0)   // ce que le firmware nous signale
#define MCU2HOST_SW_INT_ENA     WFDMA0(0x1F4)
#define MCU_CMD_WAKE_RX_PCIE    (1u << 0)
// Les bits suivants : le firmware a vu une erreur chez lui et se répare tout seul.
// Il nous demande d'arrêter les anneaux, puis nous dit où il en est (voir recover
// dans mt7902.c). Linux les nomme pour cette carte mais ne s'en sert que dans son
// pilote des MT7915, d'où vient l'ordre des étapes.
#define MCU_CMD_STOP_DMA_RELOAD (1u << 1)       //   arrête les anneaux, et recharge-moi
#define MCU_CMD_STOP_DMA        (1u << 2)       //   arrête les anneaux
#define MCU_CMD_RESET_DONE      (1u << 3)       //   je me suis remis à zéro
#define MCU_CMD_RECOVERY_DONE   (1u << 4)       //   j'ai fini de me réparer
#define MCU_CMD_NORMAL_STATE    (1u << 5)       //   je travaille de nouveau

#define HOST_INT_STA            WFDMA0(0x200)   // causes d'interruption ; écrire 1 efface
#define HOST_INT_ENA            WFDMA0(0x204)   // celles qu'on laisse passer
#define INT_RX_DONE_EVENT       (1u << 0)       //   un message dans l'anneau de réception 0
#define INT_RX_DONE_DATA        (1u << 2)       //   une trame dans l'anneau 2
#define INT_TX_DONE_DATA        (1u << 4)       //   anneau d'émission 0
#define INT_TX_DONE_FWDL        (1u << 26)      //   anneau d'émission 16
#define INT_MCU_CMD             (1u << 29)      //   le firmware a écrit dans MCU_CMD

#define GLO_CFG                 WFDMA0(0x208)
#define GLO_TX_DMA_EN           (1u << 0)
#define GLO_TX_DMA_BUSY         (1u << 1)
#define GLO_RX_DMA_EN           (1u << 2)
#define GLO_RX_DMA_BUSY         (1u << 3)
#define GLO_DMA_SIZE(n)         ((uint32_t)(n) << 4)
#define GLO_TX_WB_DDONE         (1u << 6)
#define GLO_FIFO_DIS_CHECK      (1u << 11)
#define GLO_FIFO_LITTLE_ENDIAN  (1u << 12)
#define GLO_RX_WB_DDONE         (1u << 13)
#define GLO_DISP_BASE_PTR_CHAIN_EN (1u << 15)
#define GLO_OMIT_RX_INFO_PFET2  (1u << 21)
#define GLO_OMIT_RX_INFO        (1u << 27)
#define GLO_OMIT_TX_INFO        (1u << 28)
#define GLO_CLK_GAT_DIS         (1u << 30)

#define RST_DTX_PTR             WFDMA0(0x20C)   // remettre à 0 les positions d'émission
#define GLO_CFG_EXT0            WFDMA0(0x2B0)
#define EXT0_TX_DMASHDL_EN      (1u << 6)
#define PRI_DLY_INT_CFG0        WFDMA0(0x2F0)   // regrouper les interruptions (0 = non)

// Un anneau se règle par quatre registres à la suite. Les anneaux d'émission
// commencent à TX_RING(0), ceux de réception à RX_RING(0).
#define TX_RING(n)              WFDMA0(0x300 + 0x10 * (n))
#define RX_RING(n)              WFDMA0(0x500 + 0x10 * (n))
#define RING_BASE               0x0             // adresse physique du tableau (32 bits)
#define RING_COUNT              0x4             // nombre de cases
#define RING_CPU_INDEX          0x8             // jusqu'où le pilote a rempli
#define RING_DMA_INDEX          0xC             // jusqu'où la carte a traité

// « Prefetch » : la part de la mémoire interne de la carte donnée à chaque anneau
#define TX_RING_EXT_CTRL(n)     WFDMA0(0x600 + 4 * (n))
#define RX_RING_EXT_CTRL(n)     WFDMA0(0x680 + 4 * (n))
#define PREFETCH(base, depth)   ((uint32_t)(base) << 16 | (depth))

// L'ordonnanceur d'émission de la carte, qu'on met hors circuit
#define DMASHDL_SW_CONTROL      0x7C026004
#define DMASHDL_BYPASS          (1u << 28)

// Un mot que le firmware remet à zéro quand il a touché aux anneaux en notre absence
#define WFDMA_DUMMY_CR          0x54000120
// Nos réponses au firmware pendant qu'il se répare (MT_MCU_INT_EVENT). Linux place
// ce registre en 0x55000108 pour cette famille mais ne l'y écrit jamais ; dans son
// pilote des MT7916, bâties comme celle-ci avec un seul WFDMA, il est en 0x54000108.
// On essaie celui-ci, puis l'autre.
#define HOST_EVENT              0x54000108
#define HOST_EVENT_OTHER        0x55000108
#define HOST_EVENT_DMA_STOPPED  (1u << 0)       //   nos anneaux sont arrêtés
#define HOST_EVENT_DMA_INIT     (1u << 1)       //   ils sont remis à zéro
#define HOST_EVENT_RESET_DONE   (1u << 3)       //   on a fini de notre côté
#define WFDMA_NEED_REINIT       (1u << 1)

// Les anneaux de la MT7902, et leurs tailles dans le pilote de Linux
#define TXQ_DATA                0
#define TXQ_COMMAND             15              // les commandes pour le firmware
#define TXQ_FIRMWARE            16              // les morceaux du firmware à charger
#define RXQ_EVENT               0               // les réponses et les messages
#define RXQ_DATA                2               // les trames reçues par la radio

#define TX_DATA_RING_SIZE       2048
#define TX_COMMAND_RING_SIZE    256
#define TX_FIRMWARE_RING_SIZE   128
#define RX_EVENT_RING_SIZE      512
#define RX_DATA_RING_SIZE       1536
#define RX_BUFFER_SIZE          2048

// Une case d'anneau (struct mt76_desc). La carte ne connaît ici que des adresses
// sur 32 bits : toute la mémoire partagée doit être sous 4 Go.
struct ring_slot {
    uint32_t buffer;                // adresse physique du tampon
    uint32_t control;
    uint32_t buffer1;               // un second tampon, dont on ne se sert pas
    uint32_t info;
} __attribute__((packed, aligned(4)));

#define SLOT_LENGTH(n)          ((uint32_t)(n) << 16)   // taille du tampon (14 bits)
#define SLOT_GET_LENGTH(c)      ((c) >> 16 & 0x3FFF)
#define SLOT_LAST               (1u << 30)      // dernier tampon du message
#define SLOT_DONE               (1u << 31)      // la carte a traité cette case

// ── Les commandes ──
// Devant chaque commande, 64 octets : un descripteur d'émission (32 octets, les
// mêmes que devant une trame Wi-Fi), puis l'en-tête de la commande. Tout est en
// petit-boutiste, comme sur le PC.
struct command_header {
    uint32_t txd[8];
    uint16_t length;                // tout ce qui suit txd
    uint16_t pq_id;
    uint8_t  cid;                   // la commande
    uint8_t  packet_type;
    uint8_t  set_query;
    uint8_t  sequence;              // la réponse portera le même numéro
    uint8_t  reserved0;
    uint8_t  ext_cid;
    uint8_t  s2d_index;             // 0 : du PC vers le processeur de la carte
    uint8_t  ext_cid_ack;
    uint32_t reserved1[5];
} __attribute__((packed, aligned(4)));
_Static_assert(sizeof(struct command_header) == 64, "mt7902: command header");

#define TXD0_BYTES(n)           ((uint32_t)(n) & 0xFFFF)
#define TXD0_FORMAT_COMMAND     (2u << 23)      // MT_TX_TYPE_CMD
#define TXD0_QUEUE_MCU          (0x20u << 25)   // MT_TX_MCU_PORT_RX_Q0
#define TXD1_LONG_FORMAT        (1u << 31)
#define TXD1_HEADER_COMMAND     (1u << 16)      // MT_HDR_FORMAT_CMD
#define COMMAND_PQ_ID           0x8000          // MCU_PQ_ID(port MCU, file 0x20)
#define COMMAND_PACKET_TYPE     0xA0
#define SET_QUERY_SET           1
#define SET_QUERY_NONE          3               // pour les commandes de chargement

#define CID_TARGET_ADDRESS_LEN  0x01            // « voici où ira la suite, et sa taille »
#define CID_FW_START            0x02            // démarrer le firmware
#define CID_NIC_POWER_CTRL      0x04
#define CID_PATCH_START         0x05            // comme 0x01, pour le correctif
#define CID_PATCH_FINISH        0x07
#define CID_PATCH_SEM_CONTROL   0x10            // prendre ou rendre le droit de charger
#define CID_GET_NIC_CAPABILITY  0x8A            // « qui es-tu ? », une fois le firmware lancé

// Réponses à CID_PATCH_SEM_CONTROL
#define PATCH_SEM_RELEASE       0
#define PATCH_SEM_GET           1
#define PATCH_NOT_DL_SEM_FAIL   0
#define PATCH_IS_DL             1               // le correctif est déjà dans la carte
#define PATCH_NOT_DL_SEM_SUCCESS 2              // à nous de le charger
#define PATCH_REL_SEM_SUCCESS   3

// Le mot « mode » de CID_TARGET_ADDRESS_LEN et CID_PATCH_START
#define DL_MODE_ENCRYPT         (1u << 0)       // le morceau est chiffré
#define DL_MODE_KEY_INDEX(n)    (((uint32_t)(n) & 3) << 1)
#define DL_MODE_RESET_SEC_IV    (1u << 3)
#define DL_MODE_ENCRY_MODE_SEL  (1u << 6)
#define DL_MODE_NEED_RSP        (1u << 31)      // on veut une réponse

#define FW_START_OVERRIDE       (1u << 0)       // démarrer à l'adresse qu'on donne

// ── Les commandes pour le vrai firmware ──
// Une fois le firmware lancé, il y a trois familles de commandes. Elles partent
// toutes par le même anneau, et seul l'en-tête change :
//
//   « CE »    comme celles du chargement (struct command_header), avec set_query
//             à SET. cid est le numéro de la commande.
//   « EXT »   le même en-tête, mais cid vaut toujours 0xED et le vrai numéro est
//             dans ext_cid.
//   « UNI »   un en-tête plus court (struct uni_header), et un contenu fait de
//             boîtes étiquetées. La réponse dit toujours si ça a marché.
#define CID_EXT                 0xED            // MCU_CMD_EXT_CID

#define CE_START_HW_SCAN        0x03            // chercher les réseaux
#define CE_SET_RX_FILTER        0x0A
#define CE_SET_CHAN_DOMAIN      0x0F            // les canaux permis dans ce pays
#define CE_CANCEL_HW_SCAN       0x1B
#define CE_CHIP_CONFIG          0xCA            // un réglage donné en toutes lettres
#define CE_FWLOG_2_HOST         0xC5            // envoie-nous ton journal

#define EXT_RADIO_ON_OFF_CTRL   0x05
#define EXT_EFUSE_BUFFER_MODE   0x21            // où sont les réglages d'usine de la radio
#define EXT_PROTECT_CTRL        0x3E
#define EXT_MAC_INIT_CTRL       0x46            // allumer ou éteindre le MAC
#define EXT_SET_RX_PATH         0x4E            // quelles antennes écoutent

#define UNI_DEV_INFO_UPDATE     0x01            // déclarer notre adresse MAC
#define UNI_BSS_INFO_UPDATE     0x02            // déclarer une interface (« BSS »)

struct uni_header {
    uint32_t txd[8];
    uint16_t length;                // tout ce qui suit txd
    uint16_t cid;
    uint8_t  reserved0;
    uint8_t  packet_type;
    uint8_t  fragment;
    uint8_t  sequence;
    uint16_t checksum;              // 0 : pas de somme de contrôle
    uint8_t  s2d_index;
    uint8_t  option;
    uint8_t  reserved1[4];
} __attribute__((packed, aligned(4)));
_Static_assert(sizeof(struct uni_header) == 48, "mt7902: unified command header");

// option : on veut une réponse (bit 0), commande « UNI » (bit 1), qui règle (bit 2)
#define UNI_OPTION_SET_ACK      0x07            // MCU_CMD_UNI_EXT_ACK

// La réponse à une commande « UNI », après l'en-tête du message
struct uni_result {
    uint8_t  cid;
    uint8_t  pad[3];
    uint32_t status;                // 0 : accepté
} __attribute__((packed));

// CE_CHIP_CONFIG (struct mt76_connac_config) : le réglage est un texte, comme
// « KeepFullPwr 1 » (ne t'endors pas)
struct chip_config {
    uint16_t id;
    uint8_t  type;
    uint8_t  response_type;
    uint16_t data_size;
    uint16_t reserved;
    char     data[320];
} __attribute__((packed));

// EXT_RADIO_ON_OFF_CTRL
#define RADIO_LED_CTRL_ENABLE   1
#define RADIO_ON_LED            2

// CE_SET_RX_FILTER : le firmware applique son filtre habituel
#define RX_FILTER_ENABLE        (1u << 31)

// Les drapeaux d'un canal dans CE_SET_CHAN_DOMAIN : ceux de Linux (cfg80211.h)
#define CHANNEL_NO_IR           (1u << 1)       // ne jamais émettre le premier
#define CHANNEL_RADAR           (1u << 3)       // canal partagé avec des radars

// CE_START_HW_SCAN (struct mt76_connac_hw_scan_req)
struct scan_ssid {
    uint32_t length;
    uint8_t  ssid[32];
} __attribute__((packed));

struct scan_channel {
    uint8_t band;                   // 1 : 2,4 GHz ; 2 : 5 GHz ; 3 : 6 GHz
    uint8_t channel;
} __attribute__((packed));

struct scan_request {
    uint8_t  sequence;              // revient dans le message de fin
    uint8_t  bss_index;
    uint8_t  scan_type;             // 0 : écouter seulement ; 1 : poser la question
    uint8_t  ssid_type;             // bit 0 : n'importe quel nom de réseau
    uint8_t  ssid_count;
    uint8_t  probe_count;           // questions par nom de réseau
    uint8_t  function;
    uint8_t  version;               // 1 : les champs après `elements` sont valides
    struct scan_ssid ssids[4];
    uint16_t probe_delay;
    uint16_t dwell_time;            // temps passé sur chaque canal (0 : au choix du firmware)
    uint16_t timeout;
    uint8_t  channel_type;          // 0 : tous les canaux permis ; 4 : la liste ci-dessous
    uint8_t  channel_count;
    struct scan_channel channels[32];
    uint16_t elements_size;
    uint8_t  elements[600];         // à ajouter aux questions émises
    uint8_t  more_channel_count;
    uint8_t  more_ssid_count;
    uint16_t min_dwell_time;
    struct scan_channel more_channels[32];
    struct scan_ssid more_ssids[6];
    uint8_t  bssid[6];
    uint8_t  random_mac[6];
    uint8_t  pad[63];
    uint8_t  ssid_type_ext;
} __attribute__((packed));
_Static_assert(sizeof(struct scan_request) == 1186, "mt7902: scan request");

#define SCAN_TYPE_PASSIVE       0
#define SCAN_SSID_WILDCARD      (1u << 0)
#define SCAN_FUNCTION_SPLIT     (1u << 5)       // SCAN_FUNC_SPLIT_SCAN, comme Linux

// ── Les messages de la carte ──
// Devant chaque message, 36 octets (struct mt76_connac2_mcu_rxd)
struct event_header {
    uint32_t rxd[6];                // rxd[0] : taille (16 bits), type (bits 27 à 31)
    uint16_t length;
    uint16_t packet_type_id;
    uint8_t  eid;                   // le message
    uint8_t  sequence;              // celui de la commande, 0 si personne n'a rien demandé
    uint8_t  option;
    uint8_t  reserved0;
    uint8_t  ext_eid;
    uint8_t  reserved1[2];
    uint8_t  s2d_index;
} __attribute__((packed, aligned(4)));
_Static_assert(sizeof(struct event_header) == 36, "mt7902: event header");

#define RXD0_LENGTH(v)          ((v) & 0xFFFF)
#define RXD0_FLAG(v)            ((v) >> 16 & 0xF)
#define RXD0_TYPE(v)            ((v) >> 27)
#define RXD0_TYPE_FRAME         2               // PKT_TYPE_NORMAL : une trame Wi-Fi
#define RXD0_TYPE_EVENT         7               // PKT_TYPE_RX_EVENT
#define RXD0_TYPE_FRAME_MCU     8               // PKT_TYPE_NORMAL_MCU : une trame aussi

// Les messages que le firmware envoie sans qu'on ait rien demandé
#define EVENT_LP_INFO           0x07
#define EVENT_SCAN_DONE         0x0D            // la recherche des réseaux est finie
#define EVENT_TX_DONE           0x0F
#define EVENT_BSS_BEACON_LOSS   0x13
#define EVENT_SCHED_SCAN_DONE   0x23
#define EVENT_DBG_MSG           0x27
#define EVENT_RSSI_NOTIFY       0x96
#define EVENT_COREDUMP          0xF0

// Le message EVENT_DBG_MSG (struct mt7921_debug_msg), après son en-tête. Le type 3
// est une ligne du journal du firmware, en texte.
struct debug_message {
    uint16_t id;
    uint8_t  type, flag;
    uint32_t value;
    uint16_t length;
} __attribute__((packed));
#define DEBUG_MESSAGE_LOG       3

// ── Une trame reçue ──
// Devant chaque trame, la carte pose un descripteur : six mots de 32 bits, puis
// des groupes facultatifs, annoncés par des bits de rxd[1], toujours dans cet
// ordre : 4, 1, 2, 3, 5. La trame 802.11 vient après.
#define RXD1_GROUP_1            (1u << 11)      // 4 mots : le numéro de chiffrement
#define RXD1_GROUP_2            (1u << 12)      // 2 mots : l'heure
#define RXD1_GROUP_3            (1u << 13)      // 2 mots : débit et force du signal
#define RXD1_GROUP_4            (1u << 14)      // 4 mots : copie de l'en-tête 802.11
#define RXD1_GROUP_5            (1u << 15)      // 18 mots : mesures détaillées
#define RXD1_BAND_INDEX         (1u << 28)
#define RXD2_HDR_TRANS          (1u << 13)      // en-tête déjà traduit en Ethernet
#define RXD2_HDR_OFFSET(v)      ((v) >> 14 & 3) // remplissage devant la trame, par 2 octets
#define RXD3_CHANNEL(v)         ((v) >> 8 & 0xFF)   // le canal où la carte écoutait

// La force du signal de chaque antenne (« RCPI »), un octet par antenne dans le
// second mot du groupe 3. En dBm : (rcpi - 220) / 2.
#define RCPI_TO_DBM(rcpi)       (((int)(rcpi) - 220) / 2)
// Pour les commandes de chargement, l'état de la réponse est ce 33e octet
#define EVENT_STATUS_AT         32

// La réponse à CID_GET_NIC_CAPABILITY : un compteur, puis des boîtes étiquetées
// (type sur 4 octets, longueur sur 4 octets, contenu)
#define NIC_CAP_MAC_ADDRESS     7
#define NIC_CAP_PHY             8               // son 5e octet : le nombre d'antennes
#define NIC_CAP_6G              0x18
#define NIC_CAP_CHIP_CAP        0x20

// ── Émettre une trame ──
// Devant chaque trame, 64 octets : le descripteur d'émission (8 mots, struct
// mt76_connac2 « txwi »), puis une liste d'adresses (struct mt76_connac_hw_txp) qui
// dit où est la trame elle-même. La carte lit ces 64 octets tout de suite, et la
// trame plus tard, au moment de l'émettre : la mémoire de la trame doit donc rester
// intacte jusque-là.
#define TXD0_FORMAT_FRAME       (0u << 23)      // MT_TX_TYPE_CT
#define TXD0_QUEUE(q)           ((uint32_t)(q) << 25)
#define QUEUE_MANAGEMENT        0x10            // MT_LMAC_ALTX0 : passe devant les données
#define QUEUE_DATA              0x01            // MT_LMAC_AC01 : les données ordinaires
#define TXD1_WLAN_INDEX(i)      ((uint32_t)(i) & 0x3FF)     // la case du destinataire
#define TXD1_HEADER_80211       (2u << 16)      // MT_HDR_FORMAT_802_11
#define TXD1_HEADER_WORDS(n)    ((uint32_t)(n) << 11)       // taille de l'en-tête, par 2 octets
#define TXD2_FRAME_TYPE(t)      ((uint32_t)(t) << 4)
#define TXD2_SUB_TYPE(t)        ((uint32_t)(t))
#define TXD2_HTC_VALID          (1u << 13)
#define TXD2_FIX_RATE           (1u << 31)      // le débit est dans txd[6], pas au choix de la carte
#define TXD3_REMAINING_TRIES(n) ((uint32_t)(n) << 11)
#define TXD3_BA_DISABLE         (1u << 28)
#define TXD3_PROTECT_FRAME      (1u << 1)       // à chiffrer, avec la clé du destinataire
#define TXD5_PID(p)             ((uint32_t)(p) & 0xFF)      // numéro rendu dans le compte rendu
#define TXD5_STATUS_TO_HOST     (1u << 10)      // on veut un compte rendu d'émission
#define TXD6_FIXED_BW           (1u << 2)
#define TXD6_RATE(r)            ((uint32_t)(r) << 16)
#define RATE_CCK_1              0x00            // 1 Mb/s, le débit le plus robuste en 2,4 GHz
#define RATE_OFDM_6             0x4B            // 6 Mb/s, pareil en 5 GHz (mode 1, index 11)
#define TXD7_TYPE(t)            ((uint32_t)(t) << 20)
#define TXD7_SUB_TYPE(t)        ((uint32_t)(t) << 16)
#define FIRST_PID               3               // MT_PACKET_ID_FIRST : en dessous, pas de compte rendu

struct frame_pointers {
    uint16_t msdu_id[4];            // le jeton de la trame (bit 15 : valide)
    struct {
        uint32_t buffer0;
        uint16_t length0, length1;  // bit 15 : dernier morceau
        uint32_t buffer1;
    } part[2];
} __attribute__((packed, aligned(4)));
_Static_assert(sizeof(struct frame_pointers) == 32, "mt7902: frame pointers");
#define MSDU_ID_VALID           (1u << 15)
#define PART_LAST               (1u << 15)

// Ce que la carte rend après une émission, par les anneaux de réception
#define RXD0_TYPE_TX_STATUS     0               // PKT_TYPE_TXS : émise ou non, acquittée ou non
#define RXD0_TYPE_TX_FREE       6               // PKT_TYPE_TXRX_NOTIFY : des jetons sont libres
// Dans ce message : deux mots d'en-tête, puis un mot par jeton rendu
#define TX_FREE_COUNT(word0)    ((word0) >> 16 & 0x3FF)
#define TX_FREE_PAIR            (1u << 31)      // pas un jeton : la station des suivants
#define TX_FREE_TOKEN(v)        ((v) >> 16 & 0x7FFF)
#define TXS0_ERRORS(v)          ((v) >> 16 & 7) // bit 0 : pas d'acquittement, 1 : RTS, 2 : file

// Dans le descripteur d'une trame reçue : la carte l'a-t-elle déchiffrée ?
#define RXD1_SEC_MODE(v)        ((v) >> 16 & 0x1F)      // 0 : elle n'a rien déchiffré
#define RXD1_CIPHER_MISMATCH    (1u << 23)
#define RXD1_CIPHER_LENGTH      (1u << 24)
#define RXD1_ICV_ERROR          (1u << 25)      // la vérification du chiffrement a échoué

// ── S'associer ──
#define UNI_STA_REC_UPDATE      0x03            // décrire une station (ici : la borne)
#define UNI_ROC                 0x27            // demander à rester sur un canal
#define UNI_EVENT_ROC           0x27            // le canal est accordé
#define UNI_OPTION_UNSOLICITED  (1u << 2)       // dans un message : personne ne l'a demandé

#define WTBL_PEER               1               // la case de la borne (0 : émissions sans destinataire)

// UNI_ROC, après 4 octets à zéro
struct roc_acquire {
    uint16_t tag, length;           // tag 0 (UNI_ROC_ACQUIRE)
    uint8_t bss_index, token, control_channel, sco;
    uint8_t band;                   // 1 : 2,4 GHz, 2 : 5 GHz, 3 : 6 GHz
    uint8_t bw, center_channel, center_channel2;
    uint8_t bw_from_ap, center_channel_from_ap, center_channel2_from_ap;
    uint8_t request_type;           // 0 : pour s'associer (MT7921_ROC_REQ_JOIN)
    uint32_t max_interval;          // en millisecondes
    uint8_t dbdc_band;              // 0xFF : au choix
    uint8_t reserved[3];
} __attribute__((packed));
_Static_assert(sizeof(struct roc_acquire) == 24, "mt7902: roc acquire");

struct roc_abort {
    uint16_t tag, length;           // tag 1 (UNI_ROC_ABORT)
    uint8_t bss_index, token, dbdc_band, reserved[5];
} __attribute__((packed));

// Le message UNI_EVENT_ROC, après l'en-tête du message et 4 octets
struct roc_grant {
    uint16_t tag, length;
    uint8_t bss_index, token, status, primary_channel, sco, band, width;
    uint8_t center1, center2, request_type, dbdc_band, reserved;
    uint32_t max_interval;
} __attribute__((packed));

// UNI_STA_REC_UPDATE : un en-tête, puis des boîtes (tag, taille, contenu)
struct sta_header {
    uint8_t bss_index, wlan_index_low;
    uint16_t boxes;
    uint8_t append;                 // 1 : on complète ce que le firmware sait déjà
    uint8_t muar_index, wlan_index_high, reserved;
} __attribute__((packed));

#define STA_REC_BASIC           0
#define STA_REC_RA              1
#define STA_REC_STATE           7
#define STA_REC_WTBL            13
#define STA_REC_KEY_V2          17
#define CIPHER_AES_CCMP         5               // MCU_CIPHER_AES_CCMP : le chiffrement de WPA2
#define STA_REC_PHY             0x15
#define CONNECTION_INFRA_STA    0x10001         // nous, face à une borne
#define CONNECTION_INFRA_AP     0x10002         // la borne
#define CONN_STATE_DISCONNECT   0
#define CONN_STATE_PORT_SECURE  2
#define STA_STATE_NONE          0
#define STA_STATE_ASSOC         2

// Une clé à ranger dans la case d'une station (struct sta_rec_sec). Il y a de la
// place pour deux clés ; la taille annoncée ne compte que celles qui servent.
struct sta_key {
    uint16_t tag, length;
    uint8_t add;                    // 0 : ajouter (SET_KEY), 1 : retirer
    uint8_t ciphers, reserved[2];
    struct {
        uint8_t cipher, size, key_index, key_size;
        uint8_t key[32];
    } key[2];
} __attribute__((packed));
_Static_assert(sizeof(struct sta_key) == 80, "mt7902: sta key");

struct sta_basic {
    uint16_t tag, length;
    uint32_t connection_type;
    uint8_t connection_state, qos;
    uint16_t aid;                   // notre numéro chez la borne
    uint8_t peer[6];
    uint16_t extra;                 // bit 0 : toujours ; bit 1 : nouvelle station
} __attribute__((packed));

struct sta_phy {
    uint16_t tag, length;
    uint16_t basic_rates;
    uint8_t phy_type;               // bit 0 : 1 à 11 Mb/s, bit 1 : 6 à 54 en 2,4 GHz, bit 3 : en 5 GHz
    uint8_t ampdu, rts_policy, rcpi, max_ampdu, reserved;
} __attribute__((packed));

struct sta_rates {
    uint16_t tag, length;
    uint16_t legacy;                // bits 0 à 3 : 1 à 11 Mb/s ; bits 6 à 13 : 6 à 54 Mb/s
    uint8_t rx_mcs[10];
} __attribute__((packed));

struct sta_state {
    uint16_t tag, length;
    uint32_t flags;
    uint8_t state, vht_opmode, action, reserved;
} __attribute__((packed));

// La boîte STA_REC_WTBL contient elle-même un en-tête et des boîtes : ce que la
// carte range dans sa table des stations
struct wtbl_header {
    uint8_t wlan_index_low, operation;      // 1 : vider la case puis la régler
    uint16_t boxes;
    uint8_t wlan_index_high, reserved[3];
} __attribute__((packed));

struct wtbl_generic {
    uint16_t tag, length;           // tag 0
    uint8_t peer[6], muar_index, skip_tx, cf_ack, qos, mesh, adm;
    uint16_t partial_aid;
    uint8_t baf_enable, aad_om;
} __attribute__((packed));

struct wtbl_rx {
    uint16_t tag, length;           // tag 1
    uint8_t rcid, rca1, rca2, rv, reserved[4];
} __attribute__((packed));

struct wtbl_translation {
    uint16_t tag, length;           // tag 6
    uint8_t to_ds, from_ds, no_rx_translation, reserved;
} __attribute__((packed));

// UNI_BSS_INFO_UPDATE, après 4 octets (bss_index, 0, 0, 0)
struct bss_basic {
    uint16_t tag, length;           // tag 0
    uint8_t active, omac_index, hw_bss_index, band_index;
    uint32_t connection_type;
    uint8_t connection_state;       // 0 : associé, 1 : pas associé
    uint8_t wmm_index, bssid[6];
    uint16_t bmc_tx_wlan_index, beacon_interval;
    uint8_t dtim_period, phy_mode;  // bit 0 : 5 GHz, bits 1 et 2 : 2,4 GHz
    uint16_t sta_index, nonht_basic_phy;
    uint8_t phy_mode_ext, link_index;
} __attribute__((packed));
_Static_assert(sizeof(struct bss_basic) == 32, "mt7902: bss basic");

struct bss_qos {
    uint16_t tag, length;           // tag 15
    uint8_t qos, pad[3];
} __attribute__((packed));

struct bss_channel {
    uint16_t tag, length;           // tag 2 (UNI_BSS_INFO_RLM)
    uint8_t control_channel, center_channel, center_channel2, bw;
    uint8_t tx_streams, rx_streams, short_st, ht_op_info, sco;
    uint8_t band;                   // 0 : 2,4 GHz, 1 : 5 GHz, 3 : 6 GHz
    uint8_t pad[2];
} __attribute__((packed));
_Static_assert(sizeof(struct bss_channel) == 16, "mt7902: bss channel");

#endif
