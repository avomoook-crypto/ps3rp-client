using Android.Media;

using static Ps3Remote.UiText;

namespace Ps3Remote.Mobile;

internal sealed class AndroidAudio : IDisposable
{
    private readonly AudioTrack _track;
    private readonly CancellationTokenSource _stop = new();
    private readonly Task _output;

    public AndroidAudio(nint playback)
    {
        const int sampleRate = 48000;
        int minimum = AudioTrack.GetMinBufferSize(sampleRate, ChannelOut.Stereo, Encoding.Pcm16bit);
        if (minimum <= 0) throw new InvalidOperationException(T("UnsupportedAndroidAudio"));
        _track = new AudioTrack(Android.Media.Stream.Music, sampleRate, ChannelOut.Stereo, Encoding.Pcm16bit,
            Math.Max(minimum, 3840), AudioTrackMode.Stream);
        try
        {
            _track.Play();
            _output = Task.Run(() => Output(playback, _stop.Token));
        }
        catch
        {
            _track.Release();
            _track.Dispose();
            _stop.Dispose();
            throw;
        }
    }

    private void Output(nint playback, CancellationToken stop)
    {
        const int chunk = 960;
        var buffer = new short[chunk];
        int offset = chunk;
        while (!stop.IsCancellationRequested)
        {
            if (offset == chunk)
            {
                Native.pr_audio(playback, buffer, buffer.Length * sizeof(short));
                offset = 0;
            }
            int written = _track.Write(buffer, offset, chunk - offset, WriteMode.NonBlocking);
            if (written < 0) break;
            if (written == 0) stop.WaitHandle.WaitOne(2);
            offset += written;
        }
    }

    public void Dispose()
    {
        _stop.Cancel();
        try { _output.GetAwaiter().GetResult(); }
        finally
        {
            _track.Release();
            _track.Dispose();
            _stop.Dispose();
        }
    }
}
