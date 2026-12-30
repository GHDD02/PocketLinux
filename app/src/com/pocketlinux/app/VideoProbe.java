package com.pocketlinux.app;

import android.content.Context;
import android.media.Image;
import android.media.MediaCodec;
import android.media.MediaCodecInfo;
import android.media.MediaCodecList;
import android.media.MediaDataSource;
import android.media.MediaExtractor;
import android.media.MediaFormat;
import android.os.SystemClock;
import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.nio.ByteBuffer;

/** A real 720p decode probe. Never list a software decoder as hardware acceleration. */
final class VideoProbe {
    private VideoProbe() {}

    static String run(Context context, String clip, boolean allowSoftware) throws IOException {
        ByteArrayOutputStream bytes = new ByteArrayOutputStream();
        try (InputStream in = context.getAssets().open("codecs/" + clip)) {
            byte[] buf = new byte[4096];
            for (int n; (n = in.read(buf)) >= 0;) bytes.write(buf, 0, n);
        }
        byte[] source = bytes.toByteArray();
        MediaExtractor extractor = new MediaExtractor();
        try {
            extractor.setDataSource(new MediaDataSource() {
                @Override public int readAt(long pos, byte[] dest, int offset, int size) {
                    if (pos < 0 || pos >= source.length) return -1;
                    int n = Math.min(size, source.length - (int)pos);
                    System.arraycopy(source, (int)pos, dest, offset, n);
                    return n;
                }
                @Override public long getSize() { return source.length; }
                @Override public void close() {}
            });
            if (extractor.getTrackCount() != 1) throw new IOException("Missing video track");
            extractor.selectTrack(0);
            MediaFormat format = extractor.getTrackFormat(0);
            String mime = format.getString(MediaFormat.KEY_MIME);
            MediaCodecInfo pick = null;
            for (MediaCodecInfo info : new MediaCodecList(MediaCodecList.REGULAR_CODECS).getCodecInfos()) {
                if (info.isEncoder() || info.isAlias()) continue;
                try {
                    if (!info.getCapabilitiesForType(mime).isFormatSupported(format)) continue;
                } catch (IllegalArgumentException notThisType) { continue; }
                if (info.isHardwareAccelerated() && !info.isSoftwareOnly()) {
                    pick = info;
                    break;
                }
                if (allowSoftware && pick == null) pick = info;
            }
            if (pick == null) return "unavailable";
            boolean hardware = pick.isHardwareAccelerated() && !pick.isSoftwareOnly();
            MediaCodec codec = MediaCodec.createByCodecName(pick.getName());
            try {
                format.setInteger(MediaFormat.KEY_COLOR_FORMAT,
                        MediaCodecInfo.CodecCapabilities.COLOR_FormatYUV420Flexible);
                codec.configure(format, null, null, 0);
                codec.start();
                readFrames(codec, extractor);
                return (hardware ? "HW " : "SW ") + codec.getName() + " 8/8";
            } finally { codec.release(); }
        } finally { extractor.release(); }
    }

    private static void readFrames(MediaCodec codec, MediaExtractor input) throws IOException {
        MediaCodec.BufferInfo info = new MediaCodec.BufferInfo();
        long deadline = SystemClock.elapsedRealtime() + 6000;
        int frames = 0;
        boolean sentEnd = false;
        while (SystemClock.elapsedRealtime() < deadline) {
            if (!sentEnd) {
                int slot = codec.dequeueInputBuffer(5000);
                if (slot >= 0) {
                    ByteBuffer buf = codec.getInputBuffer(slot);
                    if (buf == null) throw new IOException("Missing input buffer");
                    int size = input.readSampleData(buf, 0);
                    sentEnd = size < 0;
                    codec.queueInputBuffer(slot, 0, Math.max(size, 0), sentEnd ? 0 : input.getSampleTime(),
                            sentEnd ? MediaCodec.BUFFER_FLAG_END_OF_STREAM : 0);
                    if (!sentEnd) input.advance();
                }
            }
            int slot = codec.dequeueOutputBuffer(info, 5000);
            if (slot < 0) continue;
            try {
                if (info.size > 0 && (info.flags & MediaCodec.BUFFER_FLAG_CODEC_CONFIG) == 0) {
                    try (Image image = codec.getOutputImage(slot)) {
                        if (image == null || image.getCropRect().width() != 1280 || image.getCropRect().height() != 720)
                            throw new IOException("Unexpected frame");
                        Image.Plane y = image.getPlanes()[0];
                        int pos = image.getCropRect().centerY() * y.getRowStride()
                                + image.getCropRect().centerX() * y.getPixelStride();
                        int brightness = y.getBuffer().get(pos) & 255;
                        if (frames < 4 ? brightness > 40 : brightness < 215)
                            throw new IOException("Wrong luma on frame " + frames);
                        frames++;
                    }
                }
            } finally { codec.releaseOutputBuffer(slot, false); }
            if ((info.flags & MediaCodec.BUFFER_FLAG_END_OF_STREAM) != 0) {
                if (frames != 8) throw new IOException("Incomplete video");
                return;
            }
        }
        throw new IOException("Decode timeout");
    }
}
