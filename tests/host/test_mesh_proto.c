/* mesh_proto: a received text carries its destination, so a direct message can be told from a channel broadcast. */
#include <stdint.h>

#include "mesh_proto.h"
#include "pb_decode.h"
#include "pb_encode.h"
#include "meshtastic/mesh.pb.h"
#include "meshtastic/portnums.pb.h"
#include "test_util.h"

/* Encode FromRadio{ packet{ from, to, TEXT_MESSAGE_APP = text } }. */
static size_t text_packet(uint32_t from, uint32_t to, const char *text, uint8_t *buf, size_t cap)
{
    meshtastic_FromRadio fr = meshtastic_FromRadio_init_zero;
    fr.which_payload_variant = meshtastic_FromRadio_packet_tag;
    meshtastic_MeshPacket *p = &fr.packet;
    p->from = from;
    p->to = to;
    p->which_payload_variant = meshtastic_MeshPacket_decoded_tag;
    p->decoded.portnum = meshtastic_PortNum_TEXT_MESSAGE_APP;
    p->decoded.payload.size = (pb_size_t)strlen(text);
    memcpy(p->decoded.payload.bytes, text, strlen(text));
    pb_ostream_t os = pb_ostream_from_buffer(buf, cap);
    return pb_encode(&os, meshtastic_FromRadio_fields, &fr) ? os.bytes_written : 0;
}

static void decode_text(uint32_t from, uint32_t to, const char *text, mesh_event_t *ev)
{
    uint8_t buf[300];
    size_t n = text_packet(from, to, text, buf, sizeof(buf));
    CHECK(n > 0);
    CHECK(mesh_decode_fromradio(buf, (uint16_t)n, ev));
    CHECK_EQ_INT(ev->kind, MESH_EV_TEXT);
}

int main(void)
{
    mesh_event_t ev;

    decode_text(0x11223344, 0xdeadbeef, "private", &ev);   /* addressed to a node: a direct message */
    CHECK_EQ_INT(ev.u.text.from, 0x11223344);
    CHECK_EQ_INT(ev.u.text.to, 0xdeadbeef);
    CHECK_EQ_STR(ev.u.text.text, "private");
    CHECK(mesh_text_is_direct(ev.u.text.to));

    decode_text(0x11223344, 0xffffffff, "hello all", &ev);   /* channel broadcast */
    CHECK_EQ_INT(ev.u.text.to, MESH_BROADCAST);
    CHECK(!mesh_text_is_direct(ev.u.text.to));

    decode_text(0x11223344, 0, "no destination", &ev);   /* unknown destination is not shown as direct */
    CHECK_EQ_INT(ev.u.text.to, 0);
    CHECK(!mesh_text_is_direct(ev.u.text.to));

    /* what the app sends is a channel broadcast: the ToRadio it encodes is addressed to MESH_BROADCAST */
    uint8_t out[300];
    size_t n = mesh_encode_text("reply", out, sizeof(out));
    CHECK(n > 0);
    meshtastic_ToRadio tr = meshtastic_ToRadio_init_zero;
    pb_istream_t is = pb_istream_from_buffer(out, n);
    CHECK(pb_decode(&is, meshtastic_ToRadio_fields, &tr));
    CHECK_EQ_INT(tr.packet.to, MESH_BROADCAST);

    TEST_DONE();
}
