#include "../arbor/src/arbor.h"

typedef struct {
    Plugin * plugin;
    u32 ch_idx;
    IIR_Filter treble;
    IIR_Filter mid;
    IIR_Filter bass;
    IIR_Filter hpf;
} STR_Z;

static void str_z_init(STR_Z *amp, Plugin *plugin, u32 ch_idx) {
    *amp = (STR_Z){
        .plugin = plugin,
        .ch_idx = ch_idx,
        .treble = (IIR_Filter){.type = IIR_Filter_FirstOrderHighpass, .cutoff = 4000},
        .mid = (IIR_Filter){.type = IIR_Filter_FirstOrderHighpass, .cutoff = 900},
        .bass = (IIR_Filter){.type = IIR_Filter_FirstOrderLowpass, .cutoff = 330},
        .hpf = (IIR_Filter){.type = IIR_Filter_Highpass, .cutoff = 30, SQRT1_2},
    };
}

static void str_z_prepare(STR_Z *amp, f64 sample_rate) {
    filter_set_sample_rate(&amp->treble, sample_rate);
    filter_set_sample_rate(&amp->mid, sample_rate);
    filter_set_sample_rate(&amp->bass, sample_rate);
    filter_set_sample_rate(&amp->hpf, sample_rate);
}

static f64 str_z_saturate_sym(f64 x, f64 ceil) {
    x /= ceil;
    if (x > 1)
        x = 1;
    else if (x < -1)
        x = -1;
    f64 x5 = x * x * x * x * x;
    x = (5.0 / 4.0) * (x - x5 / 5.0);
    return x * ceil;
}

static f64x2 str_z_saturate_sym_simd(f64x2 x, f64 ceil) {
    f64x2 vceil = splat_f64x2(ceil);
    f64x2 y = div_f64x2(x, vceil);
    f64x2 top = splat_f64x2(1.0);
    u64x2 top_clip = cmp_gt_f64x2(y, top);
    y = select_f64x2(top_clip, top, y);
    f64x2 bot = splat_f64x2(-1.0);
    u64x2 bot_clip = cmp_lt_f64x2(y, bot);
    y = select_f64x2(bot_clip, bot, y);
    // f64x2 y5 = mul_f64x2(y, y);
    // y5 = mul_f64x2(y5, y5);
    // y5 = mul_f64x2(y5, y5);
    // y5 = mul_f64x2(y5, y5);
    // y5 = mul_f64x2(y5, y5);
    // y5 = div_f64x2(y5, splat_f64x2(5.0));
    // y = sub_f64x2(y, y5);
    // y = mul_f64x2(y, splat_f64x2(5.0 / 4.0));
    return mul_f64x2(y, vceil);
}

static f64 str_z_saturate_asym(f64 x, f64 p_bias, f64 n_bias) {
    if (x >= 0) {
        f64 x2 = x * x;
        x = (x + x2) / (1.0 + p_bias * x2);
    } else {
        x = x / (1.0 - n_bias * x);
    }
    return -x;
}

static f64x2 str_z_saturate_asym_simd(f64x2 x, f64 p_bias, f64 n_bias) {
    u64x2 is_pos = cmp_ge_f64x2(x, splat_f64x2(0));
    f64x2 x2 = mul_f64x2(x, x);
    f64x2 pos = div_f64x2(add_f64x2(x, x2),
        add_f64x2(splat_f64x2(1.0), mul_f64x2(splat_f64x2(p_bias), x2)));
    f64x2 neg = div_f64x2(x,
        sub_f64x2(splat_f64x2(-1.0), mul_f64x2(splat_f64x2(n_bias), x)));
    x = select_f64x2(is_pos, pos, neg);
    return mul_f64x2(x, splat_f64x2(-1.0));
}

static void str_z_process(STR_Z *amp, ParameterData *params, const f64 *in, f64 *out, u32 num_frames) {
    const f64 in_ceil = db2lin(-18.0);
    GainChannel gain_ch = params->gain_channel;
    f64 preamp_mult = gain_ch == GainChannel_High ? 8.0 : 2.0;
    f64 preamp_pb = gain_ch == GainChannel_High ? 6.0 : 1.0;
    f64 preamp_nb = gain_ch == GainChannel_High ? 8.0 : 3.0;
    for (u32 i = 0; i < num_frames; ++i) {
        f64 x = in[i];

        x = str_z_saturate_sym(x, in_ceil);

        f64 t = filter_process_sample(&amp->treble, x) *
            (get_parameter_smoothed(amp->plugin, treble, amp->ch_idx) / 10.0) * 3.0;
        f64 m = filter_process_sample(&amp->mid, x) *
            (get_parameter_smoothed(amp->plugin, mid, amp->ch_idx) / 10.0) * 2.0;
        f64 b = filter_process_sample(&amp->bass, x) *
            (get_parameter_smoothed(amp->plugin, bass, amp->ch_idx) / 10.0);

        x = (t + m + b) / 3.0;

        x *= preamp_mult * get_parameter_smoothed(amp->plugin, preamp_gain, amp->ch_idx);
        x = str_z_saturate_asym(x, preamp_pb, preamp_nb);
        x = str_z_saturate_asym(x, preamp_pb, preamp_nb);

        x *= get_parameter_smoothed(amp->plugin, master_gain, amp->ch_idx);
        x = str_z_saturate_sym(x, 1.0);

        x = filter_process_sample(&amp->hpf, x);
        out[i] = x;
    }
}
