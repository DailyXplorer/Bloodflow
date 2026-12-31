#define COBJMACROS
#include "sink.h"
#include <windows.h>
#include <objbase.h>
#include <mmreg.h>
#include <audioclient.h>
#include <mmdeviceapi.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

static const GUID kDevices = { 0xbcde0395, 0xe52f, 0x467c, { 0x8e, 0x3d, 0xc4, 0x57, 0x92, 0x91, 0x69, 0x2e } };
static const GUID kDevicesFace = { 0xa95664d2, 0x9614, 0x4f35, { 0xa7, 0x46, 0xde, 0x8d, 0xb6, 0x36, 0x17, 0xe6 } };
static const GUID kClientFace = { 0x1cb9ad4c, 0xdbfa, 0x4c32, { 0xb1, 0x78, 0xc2, 0xf5, 0x68, 0xa7, 0x03, 0xb2 } };
static const GUID kCaptureFace = { 0xc8adbd64, 0xe71e, 0x48a0, { 0xa4, 0xde, 0x18, 0x5c, 0x39, 0x5c, 0xd3, 0x17 } };
static volatile LONG over;
static double energy[400];
static volatile LONG blocks;

static double now_ms(void) { LARGE_INTEGER f, t; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&t); return t.QuadPart * 1000.0 / f.QuadPart; }

static DWORD WINAPI listen_in(void *arg) {
    (void)arg;
    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    IMMDeviceEnumerator *all; IMMDevice *dev; IAudioClient *client; IAudioCaptureClient *cap; WAVEFORMATEX *mix;
    HRESULT hr = CoCreateInstance(&kDevices, NULL, CLSCTX_ALL, &kDevicesFace, (void **)&all);
    hr = IMMDeviceEnumerator_GetDefaultAudioEndpoint(all, eRender, eConsole, &dev);
    if (FAILED(hr)) { printf("loopback: no device 0x%08lx\n", hr); return 1; }
    IMMDevice_Activate(dev, &kClientFace, CLSCTX_ALL, NULL, (void **)&client);
    IAudioClient_GetMixFormat(client, &mix);
    printf("mix %lu Hz, %u channels, %u bits\n", mix->nSamplesPerSec, mix->nChannels, mix->wBitsPerSample);
    hr = IAudioClient_Initialize(client, AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_LOOPBACK, 10000000, 0, mix, NULL);
    printf("loopback init 0x%08lx\n", hr);
    IAudioClient_GetService(client, &kCaptureFace, (void **)&cap);
    IAudioClient_Start(client);
    double start = now_ms();
    while (!over) {
        UINT32 n = 0;
        IAudioCaptureClient_GetNextPacketSize(cap, &n);
        while (n) {
            BYTE *data; UINT32 got; DWORD flags;
            IAudioCaptureClient_GetBuffer(cap, &data, &got, &flags, NULL, NULL);
            int at = (int)((now_ms() - start) / 100);
            if (!(flags & AUDCLNT_BUFFERFLAGS_SILENT) && at < 400) for (UINT32 i = 0; i < got * mix->nChannels; i++) energy[at] += fabs(((float *)data)[i]);
            blocks = at;
            IAudioCaptureClient_ReleaseBuffer(cap, got);
            IAudioCaptureClient_GetNextPacketSize(cap, &n);
        }
        Sleep(5);
    }
    return 0;
}

static void play(BflSink *s, int rate, int ms) {
    char err[128] = "";
    float pcm[960];
    static double phase;
    for (int done = 0; done < ms; done += 10) {
        for (int i = 0; i < rate / 100; i++) { phase += 440.0 * 6.283185 / rate; pcm[i * 2] = pcm[i * 2 + 1] = (float)(0.3 * sin(phase)); }
        if (bfl_sink_write(s, pcm, rate / 100, err, sizeof(err))) { printf("write failed: %s\n", err); return; }
    }
}

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    HANDLE ear = CreateThread(NULL, 0, listen_in, NULL, 0, NULL);
    Sleep(500);
    for (int rate = 44100; rate <= 48000; rate += 3900) {
        char err[128] = "";
        double t = now_ms();
        BflSink *s = bfl_sink_open(rate, (BflStop){ 0 }, err, sizeof(err));
        printf("%d Hz: open %.1f ms %s\n", rate, now_ms() - t, s ? "ok" : err);
        if (!s) continue;
        t = now_ms();
        play(s, rate, 2000);
        printf("2000 ms written in %.0f ms, latency %lld ms\n", now_ms() - t, (long long)bfl_sink_latency_ms(s));
        bfl_sink_hold(s, 1);
        long long held = bfl_sink_latency_ms(s);
        Sleep(700);
        printf("held: latency %lld then %lld ms\n", held, (long long)bfl_sink_latency_ms(s));
        bfl_sink_hold(s, 0);
        t = now_ms();
        bfl_sink_drain(s);
        printf("drained in %.0f ms, latency %lld\n", now_ms() - t, (long long)bfl_sink_latency_ms(s));
        play(s, rate, 60);
        bfl_sink_flush(s);
        printf("after a flush latency %lld\n", (long long)bfl_sink_latency_ms(s));
        play(s, rate, 500);
        bfl_sink_drain(s);
        bfl_sink_close(s);
        Sleep(400);
    }
    over = 1;
    WaitForSingleObject(ear, 2000);
    printf("heard:");
    for (int i = 0; i <= blocks && i < 400; i++) printf(" %.0f", energy[i]);
    printf("\n");
    return 0;
}
