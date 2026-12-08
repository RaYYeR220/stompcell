#include "stompcell/wav.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t rd32(const unsigned char *p) {
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static uint16_t rd16(const unsigned char *p) { return (uint16_t)(p[0] | (p[1] << 8)); }

int sc_wav_read(const char *path, sc_wav *w, char *err, size_t errlen) {
  memset(w, 0, sizeof(*w));
  FILE *f = fopen(path, "rb");
  if (!f) {
    snprintf(err, errlen, "%s: cannot open", path);
    return -1;
  }
  fseek(f, 0, SEEK_END);
  long size = ftell(f);
  fseek(f, 0, SEEK_SET);
  unsigned char *buf = malloc((size_t)size);
  if (!buf || fread(buf, 1, (size_t)size, f) != (size_t)size) {
    fclose(f);
    free(buf);
    snprintf(err, errlen, "%s: read error", path);
    return -1;
  }
  fclose(f);
  int rc = -1;
  if (size < 12 || memcmp(buf, "RIFF", 4) || memcmp(buf + 8, "WAVE", 4)) {
    snprintf(err, errlen, "%s: not a RIFF/WAVE file", path);
    goto out;
  }
  int fmt_tag = 0, ch = 0, rate = 0, bits = 0, have_fmt = 0;
  const unsigned char *data = NULL;
  uint32_t data_len = 0;
  for (long off = 12; off + 8 <= size;) {
    uint32_t len = rd32(buf + off + 4);
    const unsigned char *body = buf + off + 8;
    if (!memcmp(buf + off, "fmt ", 4) && len >= 16) {
      fmt_tag = rd16(body);
      ch = rd16(body + 2);
      rate = (int)rd32(body + 4);
      bits = rd16(body + 14);
      if (fmt_tag == 0xFFFE && len >= 40) fmt_tag = rd16(body + 24); /* extensible: subformat */
      have_fmt = 1;
    } else if (!memcmp(buf + off, "data", 4)) {
      data = body;
      data_len = len;
      if ((long)(off + 8 + len) > size) data_len = (uint32_t)(size - off - 8);
    }
    off += 8 + (long)len + (len & 1);
  }
  if (!have_fmt || !data) {
    snprintf(err, errlen, "%s: missing fmt or data chunk", path);
    goto out;
  }
  if (rate != 48000) {
    snprintf(err, errlen, "%s: sample rate %d Hz; 48000 Hz required", path, rate);
    goto out;
  }
  if (ch < 1 || ch > 8) {
    snprintf(err, errlen, "%s: %d channels not supported", path, ch);
    goto out;
  }
  int is_float = fmt_tag == 3;
  if (!(fmt_tag == 1 && (bits == 16 || bits == 24 || bits == 32)) && !(is_float && bits == 32)) {
    snprintf(err, errlen, "%s: format %d / %d-bit not supported", path, fmt_tag, bits);
    goto out;
  }
  const int bps = bits / 8;
  const size_t frames = data_len / (size_t)(bps * ch);
  w->samples = malloc((frames ? frames : 1) * sizeof(float));
  if (!w->samples) goto out;
  for (size_t i = 0; i < frames; i++) {
    double acc = 0.0;
    for (int c = 0; c < ch; c++) {
      const unsigned char *p = data + (i * (size_t)ch + (size_t)c) * (size_t)bps;
      double v;
      if (is_float) {
        float fv;
        memcpy(&fv, p, 4);
        v = fv;
      } else if (bits == 16) {
        v = (int16_t)rd16(p) / 32768.0;
      } else if (bits == 24) {
        int32_t s = (int32_t)((uint32_t)p[0] << 8 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 24) >> 8;
        v = s / 8388608.0;
      } else {
        v = (int32_t)rd32(p) / 2147483648.0;
      }
      acc += v;
    }
    w->samples[i] = (float)(acc / ch);
  }
  w->frames = frames;
  w->rate = rate;
  w->channels = ch;
  w->bits = bits;
  rc = 0;
out:
  free(buf);
  return rc;
}

void sc_wav_free(sc_wav *w) {
  free(w->samples);
  memset(w, 0, sizeof(*w));
}

static void wr32(FILE *f, uint32_t v) {
  unsigned char b[4] = {(unsigned char)v, (unsigned char)(v >> 8), (unsigned char)(v >> 16), (unsigned char)(v >> 24)};
  fwrite(b, 1, 4, f);
}
static void wr16(FILE *f, uint16_t v) {
  unsigned char b[2] = {(unsigned char)v, (unsigned char)(v >> 8)};
  fwrite(b, 1, 2, f);
}

int sc_wav_write24(const char *path, const float *x, size_t frames, int rate, int channels) {
  FILE *f = fopen(path, "wb");
  if (!f) return -1;
  const uint32_t data_len = (uint32_t)(frames * (size_t)channels * 3u);
  fwrite("RIFF", 1, 4, f);
  wr32(f, 36 + data_len);
  fwrite("WAVEfmt ", 1, 8, f);
  wr32(f, 16);
  wr16(f, 1);
  wr16(f, (uint16_t)channels);
  wr32(f, (uint32_t)rate);
  wr32(f, (uint32_t)rate * (uint32_t)channels * 3u);
  wr16(f, (uint16_t)(channels * 3));
  wr16(f, 24);
  fwrite("data", 1, 4, f);
  wr32(f, data_len);
  for (size_t i = 0; i < frames; i++) {
    float v = x[i];
    if (!isfinite(v)) v = 0.0f;
    if (v > 1.0f) v = 1.0f;
    if (v < -1.0f) v = -1.0f;
    int32_t s = (int32_t)lrintf(v * 8388607.0f);
    unsigned char b[3] = {(unsigned char)s, (unsigned char)(s >> 8), (unsigned char)(s >> 16)};
    for (int c = 0; c < channels; c++) fwrite(b, 1, 3, f);
  }
  int rc = ferror(f) ? -1 : 0;
  fclose(f);
  return rc;
}
