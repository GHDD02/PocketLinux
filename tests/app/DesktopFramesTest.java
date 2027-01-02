package com.pocketlinux.app;

import java.io.*;
import java.nio.IntBuffer;
import java.util.zip.InflaterInputStream;

public class DesktopFramesTest {
    public static void main(String[] args) throws Exception {
        DesktopFrames frames = new DesktopFrames();
        PipedInputStream pipe = new PipedInputStream(4096);
        DataInputStream in = new DataInputStream(pipe);
        DataOutputStream out = new DataOutputStream(new PipedOutputStream(pipe));
        IntBuffer src = IntBuffer.wrap(new int[]{0xff112233,2,99,3,4,99});
        src.position(3);
        frames.offer(2,2,src,3,null,0);
        assert src.position() == 3;
        Thread writer = new Thread(() -> {
            try { frames.writeTo(out); }
            catch (Exception e) { throw new AssertionError(e); }
        });
        writer.setDaemon(true);
        writer.start();
        byte[] raw = read(in,2,2,0,0,2,2);
        assert raw[0]==0x33 && raw[1]==0x22 && raw[2]==0x11 && raw[3]==-1;
        assert raw[8]==3 && raw[12]==4;
        src.put(4,77);
        frames.offer(2,2,src,3,new int[]{1,1,1,1},1);
        assert read(in,2,2,1,1,1,1)[0]==77;
        frames.offer(3,2,src,3,new int[]{2,1,1,1},1);
        assert read(in,3,2,0,0,3,2)[8]==99;
        frames.close();
        writer.join(2000);
        assert !writer.isAlive();
        System.out.println("DesktopFramesTest PASS");
    }

    private static byte[] read(DataInputStream in, int... fields) throws Exception {
        assert in.readInt()==DesktopFrames.MAGIC;
        for (int field : fields) assert in.readInt()==field;
        byte[] bytes = in.readNBytes(in.readInt());
        return new InflaterInputStream(new ByteArrayInputStream(bytes)).readAllBytes();
    }
}
