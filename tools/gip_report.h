#ifndef GIP_REPORT_H
#define GIP_REPORT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define GIP_MAX_PACKET_SIZE 512
#define GIP_MAX_LOG_EVENTS  250
#define GIP_EVENT_MAX_BYTES 64
#define GIP_MAX_EXTRA_BYTES 64

typedef struct {
    bool has_vid;
    bool has_pid;
    uint16_t vid;
    uint16_t pid;
    bool init_gip;
    bool force_seize;
    bool show_all;
    int duration_sec;
    bool enable_report;
    const char *report_path;
} gip_cli_opts_t;

typedef struct {
    bool found;
    char product[256];
    char vendor[256];
    char serial[256];
    uint16_t id_vendor;
    uint16_t id_product;
    uint16_t bcd_device;
    uint32_t location_id;

    char dev_open_result[128];
    bool has_initial_config;
    uint8_t initial_config;
    bool has_final_config;
    uint8_t final_config;
    char config_result[128];

    bool intf_selected;
    uint8_t intf_num;
    uint8_t intf_class;
    uint8_t intf_subclass;
    uint8_t intf_protocol;
    char intf_open_result[128];

    uint8_t in_pipe;
    uint16_t in_max_pkt;
    uint8_t out_pipe;
    char read_mode[64];

    bool init_gip_requested;
    char init_gip_seq[64];
    char init_gip_result[128];
} gip_device_init_info_t;

typedef struct gip_report gip_report_t;

const char *gip_command_name(uint8_t cmd);
bool gip_packets_same_state(const uint8_t *a, uint32_t len_a, const uint8_t *b, uint32_t len_b);
void gip_decode_summary(const uint8_t *buf, uint32_t len, char *out, size_t out_size);

gip_report_t *gip_report_create(const gip_cli_opts_t *opts);
void gip_report_destroy(gip_report_t *rep);
gip_device_init_info_t *gip_report_init_info(gip_report_t *rep);
void gip_report_set_result(gip_report_t *rep, double elapsed_sec, const char *finish_reason);

void gip_report_handle_packet(
    gip_report_t *rep,
    const uint8_t *buf,
    uint32_t len,
    double rel_sec,
    bool show_all
);
void gip_report_flush_omitted(gip_report_t *rep);

uint64_t gip_report_total_packets(const gip_report_t *rep);
uint64_t gip_report_total_changes(const gip_report_t *rep);

bool gip_report_write(
    const gip_report_t *rep,
    char *out_primary_path,
    size_t primary_size,
    char *out_secondary_path,
    size_t secondary_size
);

#endif /* GIP_REPORT_H */
