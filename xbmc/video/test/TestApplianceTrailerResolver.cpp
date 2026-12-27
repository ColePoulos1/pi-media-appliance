// SPDX-License-Identifier: GPL-2.0-or-later

#include "utils/JSONVariantParser.h"
#include "video/ApplianceTrailerResolver.h"

#include <gtest/gtest.h>

using namespace KODI::APPLIANCE;

TEST(TestApplianceTrailerResolver, SelectsAnAudioVideoPairOrACombinedStream)
{
  CVariant response;
  ASSERT_TRUE(CJSONVariantParser::Parse(R"({
    "playabilityStatus":{"status":"OK"}, "videoDetails":{"videoId":"aaaaaaaaaaa"},
    "streamingData":{
      "formats":[{"height":360,"mimeType":"video/mp4; codecs=avc1,mp4a",
                  "url":"https://test.googlevideo.com/videoplayback?combined"}],
      "adaptiveFormats":[
        {"height":2160,"mimeType":"video/mp4; codecs=avc1",
         "url":"https://test.googlevideo.com/videoplayback?4k"},
        {"height":1080,"mimeType":"video/mp4; codecs=avc1",
         "url":"https://test.googlevideo.com/videoplayback?hd"},
        {"mimeType":"audio/mp4","bitrate":128000,"audioTrack":{"audioIsDefault":true},
         "url":"https://test.googlevideo.com/videoplayback?original"},
        {"mimeType":"audio/mp4","bitrate":256000,
         "url":"https://test.googlevideo.com/videoplayback?dub"}
      ]}
  })", response));
  const auto select = [&] { return SelectTrailerStreams(response, "aaaaaaaaaaa"); };
  EXPECT_EQ(select().video, "https://test.googlevideo.com/videoplayback?hd");
  EXPECT_EQ(select().audio, "https://test.googlevideo.com/videoplayback?original");
  response["streamingData"]["adaptiveFormats"][2]["mimeType"] = "audio/webm";
  EXPECT_EQ(select().audio, "https://test.googlevideo.com/videoplayback?original");
  for (const auto* length : {"29", "181"})
  {
    response["videoDetails"]["lengthSeconds"] = length;
    EXPECT_TRUE(select().video.empty());
  }
  for (const auto* length : {"30", "180"})
  {
    response["videoDetails"]["lengthSeconds"] = length;
    EXPECT_FALSE(select().video.empty());
  }
  response["streamingData"]["adaptiveFormats"][1]["url"] = "";
  EXPECT_EQ(select().video, "https://test.googlevideo.com/videoplayback?combined");
  EXPECT_TRUE(select().audio.empty());
  EXPECT_TRUE(SelectTrailerStreams(response, "bbbbbbbbbbb").video.empty());
  response["playabilityStatus"]["status"] = "LOGIN_REQUIRED";
  EXPECT_TRUE(select().video.empty());
}

TEST(TestApplianceTrailerResolver, RejectsUntrustedAndIncompleteStreams)
{
  CVariant response;
  ASSERT_TRUE(CJSONVariantParser::Parse(R"({
    "playabilityStatus":{"status":"OK"}, "videoDetails":{"videoId":"aaaaaaaaaaa"},
    "streamingData":{"adaptiveFormats":[{"height":720,"mimeType":"video/mp4; codecs=avc1",
      "url":"https://test.googlevideo.com/videoplayback?noaudio"}],
      "formats":[{"height":720,"mimeType":"video/mp4; codecs=avc1,mp4a"}]}
  })", response));
  for (const auto* url : {"", "http://test.googlevideo.com/videoplayback?x",
                          "https://test.googlevideo.com.invalid/videoplayback?x",
                          "https://test.googlevideo.com/videoplayback?x|Cookie=foo",
                          "https://other.test@a.googlevideo.com/videoplayback?x"})
  {
    response["streamingData"]["formats"][0]["url"] = url;
    EXPECT_TRUE(SelectTrailerStreams(response, "aaaaaaaaaaa").video.empty());
  }
  EXPECT_TRUE(ResolveTrailer("https://example.invalid/movie.mp4", std::atomic_bool{false}).video.empty());
  EXPECT_TRUE(ResolveTrailer("/movie-trailer.mp4", std::atomic_bool{true}).video.empty());
}

TEST(TestApplianceTrailerResolver, Pi3SelectsOnlyCompatibleAvc)
{
  CVariant response;
  ASSERT_TRUE(CJSONVariantParser::Parse(R"({
    "playabilityStatus":{"status":"OK"}, "videoDetails":{"videoId":"aaaaaaaaaaa"},
    "streamingData":{"formats":[
      {"height":1080,"mimeType":"video/webm; codecs=vp09",
       "url":"https://test.googlevideo.com/videoplayback?vp9"},
      {"height":1080,"fps":60,"mimeType":"video/mp4; codecs=avc1.64002a",
       "url":"https://test.googlevideo.com/videoplayback?fast"},
      {"height":720,"fps":60,"mimeType":"video/mp4; codecs=avc1.4d401f",
       "url":"https://test.googlevideo.com/videoplayback?sdr"}]}
  })", response));
  const auto select = [&] { return SelectTrailerStreams(response, "aaaaaaaaaaa", Hardware::Pi3); };
  EXPECT_EQ(select().video, "https://test.googlevideo.com/videoplayback?sdr");
  EXPECT_EQ(SelectTrailerStreams(response, "aaaaaaaaaaa", Hardware::Pi5).video,
            "https://test.googlevideo.com/videoplayback?fast");
  response["streamingData"]["formats"][2]["qualityLabel"] = "720p HDR";
  EXPECT_TRUE(select().video.empty());
}
