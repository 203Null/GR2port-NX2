from pathlib import Path
import sys

source, output = map(Path, sys.argv[1:])
text = source.read_text().replace('#include "execution.h"\n#include "gr_context.h"', '#include "prelude.inc"')
text = text.replace("ctx->mem_base + ctx->rsi", "(void *)(uintptr_t)ctx->rsi")
text = text[:text.index("#define PAD(name, expression)")] + '#include "wrappers.inc"\n'
text = text.replace("static struct PadData sample_pad(void)", '#include "replay.inc"\n\nstatic struct PadData sample_pad(void)')
text = text.replace("#ifdef __SWITCH__\n    sample_switch(&sample);\n#endif", """    if (replay_sample(&sample)) {
        source = GR2_PAD_REPLAY;
    } else {
#ifdef __SWITCH__
        source = GR2_PAD_HID;
        sample_switch(&sample);
#endif
        if (!sample.connected) source = GR2_PAD_NO_DEVICE;
    }""")
text = text.replace("static int32_t read_pad(const GuestContext *ctx, bool buffered) {",
                    "static int32_t read_pad(const GuestContext *ctx, bool buffered) {\n    static enum Gr2PadSource last_source;")
text = text.replace("    if (sample.buttons && !pad.reported_input) {", """    if (last_source != source) {
        last_source = source;
        gr_report_pad("input source delivered to guest", sample.buttons);
    }
    if (sample.buttons && !pad.reported_input) {""")
output.write_text(text)
