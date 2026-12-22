// kernel/drivers/wifi/iwlwifi_hardware.h : les registres de la carte Wi-Fi Intel BE200
//
// Intel ne publie pas de documentation pour ses cartes Wi-Fi : la référence est
// son pilote pour Linux, « iwlwifi ». Les numéros de registres, les bits et la
// forme des structures de ce fichier en viennent (iwl-csr.h, iwl-prph.h,
// fw/api/ctxt-info-v2.h, fw/api/alive.h, pcie/internal.h), sous les noms
// d'Intel abrégés, pour pouvoir s'y reporter. Ces fichiers sont publiés sous
// deux licences au choix, GPL-2.0 ou BSD-3-Clause : denyx retient la seconde,
// qui demande de garder la mention ci-dessous.
//
//   Copyright (C) 2005-2014, 2018-2026 Intel Corporation
//   Copyright (C) 2013-2015 Intel Mobile Communications GmbH
//   Copyright (C) 2015-2017 Intel Deutschland GmbH
//
//   Redistribution and use in source and binary forms, with or without
//   modification, are permitted provided that the following conditions are met:
//
//   * Redistributions of source code must retain the above copyright notice,
//     this list of conditions and the following disclaimer.
//   * Redistributions in binary form must reproduce the above copyright notice,
//     this list of conditions and the following disclaimer in the documentation
//     and/or other materials provided with the distribution.
//   * Neither the name Intel Corporation nor the names of its contributors may
//     be used to endorse or promote products derived from this software without
//     specific prior written permission.
//
//   THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
//   AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
//   IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
//   ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT OWNER OR CONTRIBUTORS BE
//   LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
//   CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
//   SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
//   INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
//   CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
//   ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
//   POSSIBILITY OF SUCH DAMAGE.
#ifndef IWLWIFI_HARDWARE_H
#define IWLWIFI_HARDWARE_H

#include <stdint.h>

// ── Les registres directs (« CSR »), dans les 16 Ko du BAR 0 ──
#define CSR_HW_IF_CONFIG        0x000   // qui possède la carte ; aussi l'ordre de départ
#define CSR_INT_COALESCING      0x004   // (8 bits) regrouper les interruptions
#define CSR_INT                 0x008   // causes d'interruption, à l'ancienne (MSI)
#define CSR_INT_MASK            0x00C
#define CSR_FH_INT_STATUS       0x010
#define CSR_GP_CNTRL            0x024   // réveil, remise à zéro, état
#define CSR_HW_REV              0x028   // modèle et révision de la puce
#define CSR_FUNC_SCRATCH        0x02C
#define CSR_MAC_ADDR0_OTP       0x030   // adresse MAC gravée à l'usine
#define CSR_MAC_ADDR1_OTP       0x034
#define CSR_MAC_ADDR0_STRAP     0x038   // ... ou choisie par le fabricant du PC
#define CSR_MAC_ADDR1_STRAP     0x03C
#define CSR_GIO                 0x03C
#define CSR_UCODE_DRV_GP1_CLR   0x05C
#define CSR_MBOX_SET            0x088
#define CSR_HW_RF_ID            0x09C   // modèle et révision de la partie radio
#define CSR_MAC_SHADOW_CTRL     0x0A8
#define CSR_GIO_CHICKEN_BITS    0x100
#define CSR_IPC_STATE           0x110
#define CSR_CTXT_INFO_ADDR      0x118   // (64 bits) où est struct context_info
#define CSR_IML_DATA_ADDR       0x120   // (64 bits) où est le chargeur d'image
#define CSR_IML_SIZE            0x128
#define CSR_DBG_HPET_MEM        0x240
#define CSR_DBG_LINK_PWR_MGMT   0x250

#define HW_IF_BOOT_ENABLE       (1u << 1)       // lire le contexte au départ
#define HW_IF_HAP_WAKE          (1u << 19)
#define HW_IF_PCI_OWN           (1u << 22)      // la carte est au pilote
#define HW_IF_WAKE_ME           (1u << 27)

#define GP_MAC_INIT             (1u << 6)       // passer à l'état actif
#define GP_ROM_START            (1u << 7)       // lancer le programme en ROM
#define GP_MAC_STATUS           (1u << 20)      // la carte est réveillée
#define GP_MAC_ACCESS_REQ       (1u << 21)      // rester réveillée
#define GP_RF_KILL_OFF          (1u << 27)      // 1 : la radio est autorisée
#define GP_BUS_MASTER_IS_OFF    (1u << 28)      // elle ne touche plus à notre mémoire
#define GP_BUS_MASTER_OFF       (1u << 29)      // ... quand on le lui demande ici
#define GP_SW_RESET             (1u << 31)

#define GIO_L0S_DISABLED        (1u << 1)
#define GIO_CHICKEN_L1A_NO_L0S_RX (1u << 23)
#define DBG_HPET_MEM_VALUE      0xFFFF0000u
#define LINK_PWR_MGMT_DISABLED  (1u << 31)
#define MBOX_OS_ALIVE           (1u << 5)
#define GP1_RFKILL              (1u << 1)
#define GP1_CMD_BLOCKED         (1u << 2)
#define FUNC_SCRATCH_INIT       0x01010101u
#define SHADOW_CTRL_VALUE       0x800FFFFFu
#define INT_COALESCING_DEFAULT  0x40            // 64 x 32 µs = 2 ms
#define INT_BIT_ALIVE           (1u << 0)       // dans CSR_INT

// CSR_HW_REV et CSR_HW_RF_ID se découpent ainsi
#define HW_REV_TYPE(v)          (((v) & 0xFFF0) >> 4)
#define HW_REV_STEP(v)          ((v) & 0xF)
#define HW_REV_TYPE_GL          0x47            // « Gale Peak » : la BE200
#define RF_ID_TYPE(v)           (((v) & 0x0FFF000) >> 12)
#define RF_ID_STEP(v)           (((v) & 0x0000F00) >> 8)
#define RF_ID_TYPE_FM           0x112           // radio « Fm »

// ── Les registres indirects (« périphériques ») ──
// La carte en a des milliers, trop pour le BAR : on écrit leur adresse dans un
// registre, la donnée est dans un autre. Seulement quand la carte est réveillée.
#define HBUS_PRPH_WADDR         0x444
#define HBUS_PRPH_RADDR         0x448
#define HBUS_PRPH_WDAT          0x44C
#define HBUS_PRPH_RDAT          0x450
#define HBUS_WRPTR              0x460           // jusqu'où un anneau est rempli
#define WRPTR_RX_QUEUE(q)       ((uint32_t)((q) + 512) << 16)
#define PRPH_ADDRESS_MASK       0x00FFFFFFu
#define PRPH_4_BYTES            (3u << 24)

#define UMAC_OFFSET             0x300000        // à ajouter aux adresses « UMAC »
#define WFPM_CTRL               (0xA03030 + UMAC_OFFSET)
#define WFPM_OTP_CFG1           (0xA03098 + UMAC_OFFSET)
#define UMAG_SB_CPU_1_STATUS    (0xA038C0 + UMAC_OFFSET)    // état du démarrage sécurisé
#define UMAG_SB_CPU_2_STATUS    (0xA038C4 + UMAC_OFFSET)
#define UREG_CHICK              (0xA05C00 + UMAC_OFFSET)    // MSI ou MSI-X
#define CNVI_AUX_MISC_CHIP      0xA200B0
#define SD_REG_VER              0xA2B800
#define FSEQ_ERROR_CODE         0xA340C8
#define WFPM_MAC_OWNER          (1u << 31)
#define UREG_CHICK_MSIX         (1u << 25)

// ── Les interruptions en MSI-X ──
// Deux registres de causes : « FH » pour les anneaux, « HW » pour le reste. Écrire
// 1 dans un bit de cause l'efface. Dans les masques, 1 veut dire « coupée ».
#define MSIX_FH_CAUSES          0x2800
#define MSIX_FH_MASK            0x2804
#define MSIX_HW_CAUSES          0x2808
#define MSIX_HW_MASK            0x280C
#define MSIX_AUTOMASK           0x2810          // rouvrir une ligne après l'avoir servie
#define MSIX_RX_IVAR(q)         (0x2880 + (q))  // (8 bits) ligne MSI-X de la file q
#define MSIX_IVAR(cause)        (0x2890 + (cause))  // ... et de chaque autre cause
#define IVAR_NO_AUTO_CLEAR      (1u << 7)       // la cause reste jusqu'à ce qu'on l'efface

#define FH_QUEUE_0              (1u << 0)       // des messages sont arrivés
#define FH_D2S_CH0              (1u << 16)
#define FH_D2S_CH1              (1u << 17)
#define FH_S2D                  (1u << 19)
#define FH_ERROR                (1u << 21)
#define FH_USED                 (FH_QUEUE_0 | FH_D2S_CH0 | FH_D2S_CH1 | FH_S2D | FH_ERROR)

#define HW_ALIVE                (1u << 0)       // le programme en ROM a lu le contexte
#define HW_WAKEUP               (1u << 1)       // aussi : le chargeur d'image a fini
#define HW_RESET_DONE           (1u << 2)
#define HW_TOP_FATAL            (1u << 3)
#define HW_SW_ERROR             (1u << 5)       // le microcode a planté
#define HW_CT_KILL              (1u << 6)       // la puce est trop chaude
#define HW_RF_KILL              (1u << 7)
#define HW_PERIODIC             (1u << 8)
#define HW_SCD                  (1u << 26)
#define HW_FH_TX                (1u << 27)
#define HW_HW_ERROR             (1u << 29)
#define HW_HAP                  (1u << 30)
#define HW_USED                 (HW_ALIVE | HW_WAKEUP | HW_RESET_DONE | HW_TOP_FATAL | HW_SW_ERROR \
                                 | HW_CT_KILL | HW_RF_KILL | HW_PERIODIC | HW_SCD | HW_FH_TX \
                                 | HW_HW_ERROR | HW_HAP)
#define HW_ERRORS               (HW_TOP_FATAL | HW_SW_ERROR | HW_HW_ERROR)

// ── Ce que le pilote prépare en mémoire avant de lancer la carte ──
// Tout est en « little endian », l'ordre des octets d'un PC : pas de conversion.
#define DRAM_ENTRIES            64              // morceaux de microcode par partie
#define RX_RING_SIZE            512             // une puissance de 2
#define COMMAND_RING_SIZE       128
#define TFD_SIZE                256             // un descripteur d'émission

#define SCRATCH_RB_SIZE_4K      (1u << 16)      // tampons de réception de 4 Ko
#define SCRATCH_MTR_MODE        (1u << 17)
#define SCRATCH_MTR_FORMAT_256B 0xC0000u        // descripteurs d'émission de 256 octets

// Les réglages lus par le programme en ROM de la carte (« peripheral scratch »)
struct prph_scratch {
    uint16_t mac_id;                // le bas de CSR_HW_REV
    uint16_t version;
    uint16_t size;                  // de cette structure, en mots de 4 octets
    uint16_t reserved0;
    uint32_t control_flags;         // SCRATCH_...
    uint32_t control_flags_ext;
    uint64_t pnvm_address;          // réglages du fabricant : plus tard
    uint32_t pnvm_size;
    uint32_t reserved1;
    uint64_t debug_address;
    uint32_t debug_size;
    uint32_t debug_token;
    uint64_t free_ring;             // l'anneau des tampons de réception vides
    uint32_t reserved2;
    uint64_t reduce_power_address;
    uint32_t reduce_power_size;
    uint32_t reserved3;
    uint32_t step_mailbox[2];
    uint32_t fseq_override;
    uint32_t step_analog;
    uint32_t reserved4[8];
    // Où sont les morceaux du microcode, partie par partie
    uint64_t umac[DRAM_ENTRIES];
    uint64_t lmac[DRAM_ENTRIES];
    uint64_t paging[DRAM_ENTRIES];
    uint64_t fseq[8];
} __attribute__((packed));
#define PRPH_SCRATCH_SIZE_NO_FSEQ   (sizeof(struct prph_scratch) - 8 * sizeof(uint64_t))

// Ce que la carte y écrit en retour
struct prph_info {
    uint32_t boot_stage;
    uint32_t ipc_status;
    uint32_t sleep_notification;
    uint32_t reserved;
} __attribute__((packed));

// Le point de départ : son adresse va dans CSR_CTXT_INFO_ADDR
struct context_info {
    uint16_t version;
    uint16_t size;
    uint32_t config;
    uint64_t prph_info;
    uint64_t rx_closed_index;       // où la carte écrit jusqu'où elle a rempli
    uint64_t tx_tail_index;         // deux tableaux qu'on n'utilise pas, mais où
    uint64_t rx_tail_index;         //   elle écrit quand même
    uint64_t tx_head_index;
    uint16_t rx_index_count;
    uint16_t tx_index_count;
    uint64_t command_ring;          // l'anneau des commandes
    uint64_t used_ring;             // l'anneau des tampons de réception remplis
    uint16_t command_ring_size;     // log2(taille) - 3
    uint16_t used_ring_size;        // log2(taille)
    uint16_t command_doorbell;
    uint16_t used_doorbell;
    uint16_t command_msi;
    uint16_t used_msi;
    uint8_t header_footer_sizes[4];
    uint16_t rings_flags;
    uint16_t prph_info_msi;
    uint64_t prph_scratch;
    uint32_t prph_scratch_size;     // en octets
    uint32_t reserved;
} __attribute__((packed));

// Un tampon vide donné à la carte, puis le compte rendu d'un tampon rempli. `id`
// est le numéro qu'on lui a donné : elle les rend dans l'ordre qu'elle veut.
struct rx_free {
    uint16_t id;
    uint16_t reserved[3];
    uint64_t address;
} __attribute__((packed));

struct rx_used {
    uint16_t id;
    uint8_t flags;
    uint8_t reserved;
} __attribute__((packed));
#define RX_USED_FRAGMENTED      (1u << 0)       // le message continue dans le suivant

// Un message de la carte, au début d'un tampon de réception
struct rx_packet {
    uint32_t length_and_flags;      // les 14 bits du bas : taille de la suite
    uint8_t command, group;         // de quoi il s'agit
    uint16_t sequence;
    uint8_t data[];
} __attribute__((packed));
#define RX_LENGTH_MASK          0x3FFFu
#define RX_FRAME_INVALID        0x55550000u     // marque de fin, pas un message
#define GROUP_LEGACY            0
#define COMMAND_ALIVE           0x01

// « Je suis en vie » : le premier message du microcode
struct alive_lmac {
    uint32_t major, minor;
    uint8_t subtype, type, mac, opt;
    uint32_t timestamp;
    uint32_t debug[8];
} __attribute__((packed));

struct alive {
    uint16_t status;                // ALIVE_STATUS_OK
    uint16_t flags;
    struct alive_lmac lmac[2];      // la partie qui pilote la radio
    uint32_t umac_major, umac_minor;    // la partie qui gère le Wi-Fi
    uint32_t umac_debug[2];
    uint32_t sku[3];                // quelle variante de carte : pour les réglages
    uint64_t imr_address;
    uint32_t imr_size, imr_enabled;
} __attribute__((packed));
#define ALIVE_STATUS_OK         0xCAFE

_Static_assert(sizeof(struct prph_scratch) == 1724, "iwlwifi: wrong prph_scratch size");
_Static_assert(sizeof(struct context_info) == 104, "iwlwifi: wrong context_info size");
_Static_assert(sizeof(struct rx_free) == 16 && sizeof(struct rx_used) == 4,
               "iwlwifi: wrong rx descriptor size");
_Static_assert(sizeof(struct alive) == 144, "iwlwifi: wrong alive size");

#endif
