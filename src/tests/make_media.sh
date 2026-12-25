#!/usr/bin/env bash
# Genera los videos de prueba con FFmpeg, en paralelo. Uso: make_media.sh carpeta
set -u
D="$1"; mkdir -p "$D"
V="testsrc2=size=320x240:rate=30:duration=12,noise=alls=12:allf=t"
A="anoisesrc=d=12:c=pink:r=48000:a=0.4"
X264="-c:v libx264 -preset veryfast -threads 2 -pix_fmt yuv420p"
AAC="-c:a aac -b:a 128k"
ff() { local out="$D/$1"; shift; [ -s "$out" ] || ffmpeg -v error -nostdin -y "$@" "$out" || echo "FALLO $out"; }
src() { echo "-f lavfi -i $V -f lavfi -i $A"; }

ff h264_b.mp4        $(src) $X264 -bf 3 -g 60 $AAC &
ff h264_nob.mp4      $(src) $X264 -bf 0 -g 45 $AAC -movflags +faststart &
ff h264_open.mp4     $(src) $X264 -x264-params open-gop=1:bframes=3:keyint=48:min-keyint=48:scenecut=0 $AAC &
ff hevc_closed.mp4   $(src) -c:v libx265 -preset ultrafast -x265-params open-gop=0:bframes=3:keyint=60:log-level=error -tag:v hvc1 $AAC &
ff hevc_open.mp4     $(src) -c:v libx265 -preset fast -x265-params open-gop=1:bframes=4:keyint=48:min-keyint=48:scenecut=0:log-level=error -tag:v hvc1 $AAC &
ff av1.mp4           $(src) -c:v libsvtav1 -preset 12 -g 60 -svtav1-params lp=2 $AAC &
ff vfr.mp4           -f lavfi -i "$V,select='not(mod(n\,7))+lt(mod(n\,40)\,22)'" -f lavfi -i $A -fps_mode vfr $X264 -bf 2 -g 50 $AAC &
ff two_audio.mp4     $(src) -f lavfi -i "anoisesrc=d=12:c=white:r=44100:a=0.3:seed=9" -map 0:v -map 1:a -map 2:a $X264 -bf 2 -g 60 $AAC &
ff no_audio.mp4      -f lavfi -i $V $X264 -bf 2 -g 60 &
ff opus.mp4          $(src) $X264 -bf 2 -g 60 -c:a libopus -b:a 96k &
ff pcm.mov           $(src) $X264 -bf 2 -g 60 -c:a pcm_s16le -timecode 01:00:00:00 &
ff prores.mov        $(src) -c:v prores_ks -profile:v 0 -threads 2 $AAC &
ff ntsc.mp4          -f lavfi -i "testsrc2=size=320x240:rate=30000/1001:duration=12,noise=alls=12:allf=t" -f lavfi -i "anoisesrc=d=12:c=pink:r=44100:a=0.4" $X264 -bf 3 -g 60 $AAC &
ff long_gop.mp4      $(src) $X264 -bf 3 -g 600 -keyint_min 600 -sc_threshold 0 $AAC &
printf '1\n00:00:01,000 --> 00:00:04,000\nuno\n\n2\n00:00:05,000 --> 00:00:09,000\ndos\n' > "$D/s.srt"
ff subs.mp4          $(src) -i "$D/s.srt" -map 0:v -map 1:a -map 2:s $X264 -bf 2 -g 60 $AAC -c:s mov_text &
ff audio_corto.mp4   -f lavfi -i "testsrc2=size=320x240:rate=30:duration=10" -f lavfi -i "anoisesrc=d=6:c=pink:r=48000:a=0.4" $X264 -bf 2 -g 150 -keyint_min 150 -sc_threshold 0 $AAC &
ff audio_largo.mp4   -f lavfi -i "testsrc2=size=320x240:rate=30:duration=5" -f lavfi -i "anoisesrc=d=9:c=pink:r=48000:a=0.4" $X264 -bf 2 -g 60 $AAC &
wait
ff rot90.mp4         -display_rotation 90 -i "$D/h264_b.mp4" -c copy -metadata title="Prueba ñ" -metadata location="+48.8584+002.2945/" -metadata creation_time=2024-05-06T07:08:09Z &
ff other_size.mp4    -f lavfi -i "testsrc2=size=640x360:rate=30:duration=4" -f lavfi -i "anoisesrc=d=4:r=48000" $X264 $AAC &
ff fragmented.mp4    -i "$D/h264_b.mp4" -c copy -movflags frag_keyframe+empty_moov &
ff fragmented_obs.mp4 -i "$D/h264_b.mp4" -c copy -movflags frag_keyframe+empty_moov+default_base_moof &
ff fragmented_neg.mp4 -i "$D/h264_b.mp4" -c copy -movflags frag_keyframe+empty_moov+default_base_moof+negative_cts_offsets &
# Las opciones de OBS, con las pistas juntas y con una que empieza más tarde.
OBS="-c copy -movflags frag_keyframe+empty_moov+delay_moov"
ff fragmented_delay.mp4      -i "$D/h264_b.mp4" $OBS &
ff fragmented_vfr.mp4        -i "$D/vfr.mp4" $OBS &
ff fragmented_opus.mp4       -i "$D/opus.mp4" $OBS &
ff fragmented_pcm.mov        -i "$D/pcm.mov" -map 0:v -map 0:a -write_tmcd 0 $OBS &
ff fragmented_late_audio.mp4 -i "$D/h264_b.mp4" -itsoffset 0.3 -i "$D/h264_b.mp4" -map 0:v -map 1:a $OBS &
ff fragmented_late_video.mp4 -itsoffset 0.3 -i "$D/h264_b.mp4" -i "$D/h264_b.mp4" -map 0:v -map 1:a $OBS &
# El primer fragmento va en las tablas del moov.
ff fragmented_moov.mp4       -i "$D/h264_b.mp4" -c copy -movflags frag_keyframe &
# Sin lista de edición: el retraso solo está en el tfdt de cada pista.
TFDT="-c copy -copyts -avoid_negative_ts disabled -movflags frag_keyframe+empty_moov+default_base_moof+frag_discont"
ff fragmented_tfdt_audio.mp4 -i "$D/h264_b.mp4" -itsoffset 0.3 -i "$D/h264_b.mp4" -map 0:v -map 1:a $TFDT &
ff fragmented_tfdt_video.mp4 -itsoffset 0.3 -i "$D/h264_b.mp4" -i "$D/h264_b.mp4" -map 0:v -map 1:a $TFDT &
ff frag_live.mp4     -i "$D/h264_b.mp4" -output_ts_offset 5000 -c copy -movflags frag_keyframe+empty_moov+default_base_moof+frag_discont &
ff frag_every.mp4    -i "$D/h264_b.mp4" -c copy -movflags frag_every_frame+empty_moov+default_base_moof &
ff frag_dash.mp4     -i "$D/h264_b.mp4" -map 0:v -c copy -movflags frag_keyframe+dash+empty_moov+default_base_moof+global_sidx &
ff frag_one.mp4      -i "$D/h264_b.mp4" -t 0.9 -c copy -movflags frag_keyframe &  # declara fragmentos y no trae ninguno
ff clip.mkv          -i "$D/h264_b.mp4" -c copy &
ff same_a.mp4        -i "$D/h264_b.mp4" -t 6 -c copy &
ff same_b.mp4        -ss 6 -i "$D/h264_b.mp4" -c copy -video_track_timescale 30000 &
wait
# Una grabación interrumpida: el último fragmento quedó a medias.
[ -s "$D/fragmented_cut.mp4" ] || head -c $(($(stat -c %s "$D/fragmented_delay.mp4") * 7 / 10)) "$D/fragmented_delay.mp4" > "$D/fragmented_cut.mp4"
ls "$D" | wc -l
