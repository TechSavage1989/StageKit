// Smart Key: a chroma key that finds the screen's colour, follows it, keys
// an unevenly lit screen evenly and cleans the screen's colour off what it
// keeps. Included by ambient-test.cpp; run alone with
// STAGEKIT_TEST_ONLY_SMART_KEY (its own run in tests/run-tests.sh), frames in
// $out/smart-key for docs/images/smart-key.png.
#pragma once

#include <functional>

// A stand-in camera in front of a coloured screen, drawn on the CPU. The
// screen's colour, a change of hue across it (uneven lighting), a shadow on
// it and the subject's spill can be changed between frames.
struct KeyScene {
	uint8_t screen[3] = {40, 190, 70}; // the screen in the middle
	int hue_drift = 0;                 // added to red on the left, to blue on the right (0..255)
	bool shadow = true;                // a darker band on the screen's lower right
	int version = 0;
};

static KeyScene g_key_scene;
static gs_texture_t *g_key_texture = nullptr;
static int g_key_texture_version = -1;
constexpr uint32_t kKeyW = 320, kKeyH = 180;
// The subject: a disc of skin and a grey shirt below it, its edge soft over
// 6 px and tinted by the screen within 8 px of it.
constexpr int kSubjectX = 160, kSubjectY = 80, kSubjectR = 45;
static const uint8_t kSkin[3] = {205, 150, 120};

// How much of (x, y) is the subject, 0..1, and its own colour there.
static float key_subject_at(int x, int y, float own[3])
{
	const float dx = (float)(x - kSubjectX), dy = (float)(y - kSubjectY);
	const float d = std::sqrt(dx * dx + dy * dy) - (float)kSubjectR;
	float cover = std::clamp(0.5f - d / 6.0f, 0.0f, 1.0f);
	for (int i = 0; i < 3; i++)
		own[i] = kSkin[i] / 255.0f;
	// The shirt: a block under the disc.
	if (x >= 110 && x < 210 && y >= 115) {
		const float sd = std::min({(float)(x - 110), (float)(209 - x), (float)(y - 115) + 20.0f});
		const float shirt = std::clamp(sd / 3.0f, 0.0f, 1.0f);
		if (shirt > cover) {
			cover = shirt;
			own[0] = own[1] = own[2] = 0.45f;
		}
	}
	return cover;
}

static void key_screen_at(const KeyScene &s, int x, int y, float out[3])
{
	const float across = (float)x / (kKeyW - 1) * 2.0f - 1.0f; // -1 left .. 1 right
	float c[3] = {s.screen[0] / 255.0f, s.screen[1] / 255.0f, s.screen[2] / 255.0f};
	const float drift = s.hue_drift / 255.0f;
	if (across < 0.0f)
		c[0] += drift * -across;
	else
		c[2] += drift * across;
	// Brighter in the middle, as a lit screen is.
	const float lit = 1.0f - 0.15f * across * across;
	float dim = lit;
	if (s.shadow && x > 220 && y > 120)
		dim *= 0.6f;
	for (int i = 0; i < 3; i++)
		out[i] = std::clamp(c[i] * dim, 0.0f, 1.0f);
}

static void key_scene_pixel(const KeyScene &s, int x, int y, uint8_t *p)
{
	float screen[3], own[3];
	key_screen_at(s, x, y, screen);
	const float cover = key_subject_at(x, y, own);
	// Spill: the screen's light on the subject near its edge.
	const float dx = (float)(x - kSubjectX), dy = (float)(y - kSubjectY);
	const float inside = (float)kSubjectR - std::sqrt(dx * dx + dy * dy);
	float spill = inside > 0.0f && inside < 8.0f ? 0.35f * (1.0f - inside / 8.0f) : 0.0f;
	// The screen's light on the grey shirt's sides.
	if (y >= 125 && ((x >= 110 && x < 118) || (x >= 202 && x < 210)))
		spill = std::max(spill, 0.2f);
	for (int i = 0; i < 3; i++) {
		const float lit = own[i] * (1.0f - spill) + screen[i] * spill;
		p[i] = (uint8_t)std::lround(std::clamp(lit * cover + screen[i] * (1.0f - cover), 0.0f, 1.0f) * 255.0f);
	}
	p[3] = 255;
}

static void register_key_scene_kind()
{
	static bool registered = false;
	if (registered)
		return;
	registered = true;
	obs_source_info k = {};
	k.id = "stagekit_test_greenscreen";
	k.type = OBS_SOURCE_TYPE_INPUT;
	k.output_flags = OBS_SOURCE_VIDEO | OBS_SOURCE_CUSTOM_DRAW;
	k.get_name = [](void *) {
		return "Camera in front of a screen (stand-in)";
	};
	k.create = [](obs_data_t *, obs_source_t *) -> void * {
		return new int(0);
	};
	k.destroy = [](void *data) {
		delete static_cast<int *>(data);
	};
	k.get_width = [](void *) -> uint32_t {
		return kKeyW;
	};
	k.get_height = [](void *) -> uint32_t {
		return kKeyH;
	};
	k.video_render = [](void *, gs_effect_t *) {
		const KeyScene s = g_key_scene;
		if (!g_key_texture || g_key_texture_version != s.version) {
			std::vector<uint8_t> px(size_t(kKeyW) * kKeyH * 4);
			for (int y = 0; y < (int)kKeyH; y++)
				for (int x = 0; x < (int)kKeyW; x++)
					key_scene_pixel(s, x, y, &px[(size_t(y) * kKeyW + x) * 4]);
			if (g_key_texture)
				gs_texture_destroy(g_key_texture);
			const uint8_t *planes[] = {px.data()};
			g_key_texture = gs_texture_create(kKeyW, kKeyH, GS_RGBA, 1, planes, 0);
			g_key_texture_version = s.version;
		}
		gs_effect_t *def = obs_get_base_effect(OBS_EFFECT_DEFAULT);
		gs_effect_set_texture(gs_effect_get_param_by_name(def, "image"), g_key_texture);
		while (gs_effect_loop(def, "Draw"))
			gs_draw_sprite(g_key_texture, 0, kKeyW, kKeyH);
	};
	obs_register_source(&k);
}

struct KeyNow {
	int r = 0, g = 0, b = 0;
	bool found = false;
	int looks = 0;
};

static KeyNow key_now(obs_source_t *filter)
{
	KeyNow k;
	calldata_t cd;
	calldata_init(&cd);
	if (proc_handler_call(obs_source_get_proc_handler(filter), "get_key", &cd)) {
		long long v = 0;
		calldata_get_int(&cd, "r", &v);
		k.r = (int)v;
		calldata_get_int(&cd, "g", &v);
		k.g = (int)v;
		calldata_get_int(&cd, "b", &v);
		k.b = (int)v;
		calldata_get_bool(&cd, "found", &k.found);
		calldata_get_int(&cd, "looks", &v);
		k.looks = (int)v;
	}
	calldata_free(&cd);
	return k;
}

// Draws the source a few frames running (each on a new video frame), as OBS
// would, and gives the last.
static std::vector<uint8_t> key_frames(obs_source_t *src, int frames)
{
	std::vector<uint8_t> px;
	for (int i = 0; i < frames; i++) {
		sleep_ms(40);
		px = render(src, kKeyW, kKeyH);
	}
	return px;
}

static const uint8_t *key_px(const std::vector<uint8_t> &px, int x, int y)
{
	return &px[(size_t(y) * kKeyW + x) * 4];
}

// The most alpha left anywhere on the screen, away from the subject.
static int key_screen_alpha(const std::vector<uint8_t> &px)
{
	int most = 0;
	float own[3];
	for (int y = 0; y < (int)kKeyH; y++)
		for (int x = 0; x < (int)kKeyW; x++) {
			const float dx = (float)(x - kSubjectX), dy = (float)(y - kSubjectY);
			if (std::sqrt(dx * dx + dy * dy) < kSubjectR + 8 || key_subject_at(x, y, own) > 0.0f ||
			    (x >= 104 && x < 216 && y >= 109))
				continue;
			most = std::max(most, (int)key_px(px, x, y)[3]);
		}
	return most;
}

static bool key_near(const KeyNow &k, const uint8_t want[3], int within)
{
	return std::abs(k.r - want[0]) <= within && std::abs(k.g - want[1]) <= within &&
	       std::abs(k.b - want[2]) <= within;
}

static void key_set(obs_source_t *filter, const std::function<void(obs_data_t *)> &change)
{
	obs_data_t *s = obs_source_get_settings(filter);
	change(s);
	obs_source_update(filter, s);
	obs_data_release(s);
}

static void smart_key_test(const std::string &dir)
{
	printf("\n[smart key: finds the screen, follows the light, keys evenly, cleans the edges]\n");
	register_key_scene_kind();
	if (std::system(("rm -rf '" + dir + "' && mkdir -p '" + dir + "'").c_str()) != 0)
		printf("  (could not make %s)\n", dir.c_str());
	g_key_scene = KeyScene{};
	g_key_scene.version = 1;

	obs_source_t *cam = obs_source_create("stagekit_test_greenscreen", "SK Camera", nullptr, nullptr);
	obs_source_t *filter = obs_source_create_private("stagekit_smart_key", "SK Smart Key", nullptr);
	CHECK(cam && filter, "the filter is made");
	if (!cam || !filter) {
		obs_source_release(filter);
		obs_source_release(cam);
		return;
	}
	obs_source_filter_add(cam, filter);
	obs_source_set_enabled(filter, false);
	const std::vector<uint8_t> before = render(cam, kKeyW, kKeyH);
	write_frame(dir + "/1_camera.rgba", before, kKeyW, kKeyH);
	obs_source_set_enabled(filter, true);

	// 1. Found by itself.
	std::vector<uint8_t> px = key_frames(cam, 12);
	KeyNow k = key_now(filter);
	CHECK(k.found, "the screen's colour is found by itself (%d, %d, %d)", k.r, k.g, k.b);
	CHECK(std::abs(k.r - 40) < 25 && std::abs(k.g - 175) < 25 && std::abs(k.b - 70) < 25,
	      "and it is the screen's green (%d, %d, %d; the screen is 40, 190, 70 in the middle)", k.r, k.g, k.b);
	write_frame(dir + "/2_keyed.rgba", px, kKeyW, kKeyH);

	// 2. The screen is gone, shadow and dim edges too; the subject is whole.
	const int left = key_screen_alpha(px);
	CHECK(left <= 8, "the whole screen is removed, its shadow and darker sides too (most alpha %d)", left);
	const uint8_t *centre = key_px(px, kSubjectX, kSubjectY);
	CHECK(centre[3] >= 250 && std::abs(centre[0] - kSkin[0]) <= 6 && std::abs(centre[1] - kSkin[1]) <= 6 &&
		      std::abs(centre[2] - kSkin[2]) <= 6,
	      "the subject is kept whole and its colour unchanged (%d, %d, %d, alpha %d)", centre[0], centre[1],
	      centre[2], centre[3]);
	const uint8_t *shirt = key_px(px, 160, 160);
	CHECK(shirt[3] >= 250 && std::abs(shirt[0] - shirt[1]) <= 4, "grey clothes are kept, still grey (%d, %d, %d)",
	      shirt[0], shirt[1], shirt[2]);

	// 3. Spill: the screen's green on the grey shirt's side is taken off.
	const int sx = 114, sy = 150;
	auto greenness = [](const uint8_t *p) {
		return p[1] - (p[0] + p[2]) / 2;
	};
	const uint8_t *was = key_px(before, sx, sy);
	const uint8_t *now = key_px(px, sx, sy);
	CHECK(greenness(was) > 15 && greenness(now) < greenness(was) / 2 && now[3] >= 240,
	      "the screen's green is taken off the shirt's side (green %d before, %d after, alpha %d)", greenness(was),
	      greenness(now), now[3]);

	// 4. Clean edge colours: a pixel half subject, half screen shows the
	// subject's colour, not the screen's.
	// The left edge's pixel that is about 40 % subject.
	const int ey = kSubjectY;
	int ex = kSubjectX - kSubjectR;
	{
		float own[3], best = 1.0f;
		for (int x = kSubjectX - kSubjectR - 4; x < kSubjectX - kSubjectR + 4; x++) {
			const float off = std::fabs(key_subject_at(x, ey, own) - 0.4f);
			if (off < best) {
				best = off;
				ex = x;
			}
		}
	}
	const uint8_t *edge = key_px(px, ex, ey);
	CHECK(edge[3] > 40 && edge[3] < 230, "an edge pixel is partly kept (alpha %d)", edge[3]);
	CHECK(edge[0] > edge[1], "and shows the subject's warm colour, not the screen's (%d, %d, %d)", edge[0], edge[1],
	      edge[2]);
	key_set(filter, [](obs_data_t *s) {
		obs_data_set_bool(s, "unmix", false);
		obs_data_set_double(s, "spill", 0.0);
	});
	std::vector<uint8_t> plain = key_frames(cam, 3);
	const uint8_t *edge_plain = key_px(plain, ex, ey);
	CHECK(edge_plain[1] - edge_plain[0] > edge[1] - edge[0] + 20,
	      "without Clean edge colours and spill the same edge is greener (%d, %d, %d)", edge_plain[0],
	      edge_plain[1], edge_plain[2]);
	key_set(filter, [](obs_data_t *s) {
		obs_data_set_bool(s, "unmix", true);
		obs_data_set_double(s, "spill", 60.0);
	});

	// 5. Uneven lighting: the screen's hue drifts to yellow-green on the left
	// and blue-green on the right. Judged against one colour the far sides
	// show; against the screen's colour where they are they do not.
	g_key_scene.hue_drift = 100;
	g_key_scene.version++;
	key_set(filter, [](obs_data_t *s) { obs_data_set_bool(s, "even_light", false); });
	key_frames(cam, 4);
	key_set(filter, [](obs_data_t *s) { obs_data_set_double(s, "similarity", 25.0); });
	std::vector<uint8_t> uneven_off = key_frames(cam, 6);
	key_set(filter, [](obs_data_t *s) { obs_data_set_bool(s, "even_light", true); });
	std::vector<uint8_t> uneven_on = key_frames(cam, 75); // 3 s: learnt outward from the middle
	const int off_left = key_screen_alpha(uneven_off), on_left = key_screen_alpha(uneven_on);
	CHECK(off_left > 60 && on_left <= 16,
	      "an unevenly lit screen keys evenly with Even out uneven lighting (most alpha %d; %d without)", on_left,
	      off_left);
	write_frame(dir + "/3_uneven_one_colour.rgba", uneven_off, kKeyW, kKeyH);
	write_frame(dir + "/4_uneven_evened.rgba", uneven_on, kKeyW, kKeyH);
	const uint8_t *centre_on = key_px(uneven_on, kSubjectX, kSubjectY);
	CHECK(centre_on[3] >= 250, "and the subject is still whole (alpha %d)", centre_on[3]);
	key_set(filter, [](obs_data_t *s) { obs_data_set_double(s, "similarity", 40.0); });
	g_key_scene.hue_drift = 0;
	g_key_scene.version++;

	// 6. The light changes: a brighter, bluer green. The key follows it and
	// the screen stays removed. Looks are few: not every frame.
	key_frames(cam, 5);
	const int looks_before = key_now(filter).looks;
	g_key_scene.screen[0] = 30;
	g_key_scene.screen[1] = 220;
	g_key_scene.screen[2] = 140;
	g_key_scene.version++;
	px = key_frames(cam, 60); // about 2.4 s at 25 drawings a second
	k = key_now(filter);
	const uint8_t lit[3] = {30, 210, 140};
	CHECK(key_near(k, lit, 30), "the key follows a change of light (%d, %d, %d; the screen is now 30, 220, 140)",
	      k.r, k.g, k.b);
	CHECK(key_screen_alpha(px) <= 8, "and the screen stays removed (most alpha %d)", key_screen_alpha(px));
	const int looks = k.looks - looks_before;
	CHECK(looks >= 2 && looks <= 10, "the picture was looked at %d times in about 2.4 s, not every frame", looks);
	write_frame(dir + "/5_light_changed.rgba", px, kKeyW, kKeyH);

	// 7. Off: found once, never followed.
	key_set(filter, [](obs_data_t *s) { obs_data_set_int(s, "key_follow", 0); });
	key_frames(cam, 40); // the glide under way ends
	const KeyNow held = key_now(filter);
	g_key_scene.screen[0] = 60;
	g_key_scene.screen[1] = 170;
	g_key_scene.screen[2] = 40;
	g_key_scene.version++;
	key_frames(cam, 25);
	k = key_now(filter);
	CHECK(k.looks == held.looks && std::abs(k.r - held.r) <= 3 && std::abs(k.g - held.g) <= 3 &&
		      std::abs(k.b - held.b) <= 3,
	      "with Follow lighting changes off the key stays (%d looks, then %d)", held.looks, k.looks);
	// Find the colour now: looked at once and taken at once.
	obs_properties_t *props = obs_source_properties(filter);
	obs_property_t *find = obs_properties_get(props, "find_now");
	CHECK(find && obs_property_get_type(find) == OBS_PROPERTY_BUTTON, "the window has Find the colour now");
	if (find)
		obs_property_button_clicked(find, filter);
	key_frames(cam, 6);
	k = key_now(filter);
	const uint8_t moved[3] = {60, 160, 40};
	CHECK(k.looks == held.looks + 1 && key_near(k, moved, 30),
	      "Find the colour now takes the new colour at once (%d, %d, %d)", k.r, k.g, k.b);
	key_set(filter, [](obs_data_t *s) { obs_data_set_int(s, "key_follow", 2); });

	// 8. A blue screen, found as blue.
	g_key_scene.screen[0] = 30;
	g_key_scene.screen[1] = 70;
	g_key_scene.screen[2] = 210;
	g_key_scene.version++;
	key_set(filter, [](obs_data_t *s) { obs_data_set_int(s, "key_mode", 2); });
	px = key_frames(cam, 12);
	k = key_now(filter);
	CHECK(k.b > k.g + 60 && k.b > k.r + 60, "Blue screen finds the blue (%d, %d, %d)", k.r, k.g, k.b);
	CHECK(key_screen_alpha(px) <= 8 && key_px(px, kSubjectX, kSubjectY)[3] >= 250,
	      "and keys it (screen alpha %d, subject %d)", key_screen_alpha(px), key_px(px, kSubjectX, kSubjectY)[3]);
	write_frame(dir + "/6_blue_screen.rgba", px, kKeyW, kKeyH);
	// Automatic on the blue screen too.
	key_set(filter, [](obs_data_t *s) { obs_data_set_int(s, "key_mode", 0); });
	px = key_frames(cam, 12);
	k = key_now(filter);
	CHECK(k.b > k.g + 60 && key_screen_alpha(px) <= 8, "Find it automatically finds a blue screen too (%d, %d, %d)",
	      k.r, k.g, k.b);

	// 9. A chosen colour: magenta, never looked for.
	g_key_scene.screen[0] = 200;
	g_key_scene.screen[1] = 40;
	g_key_scene.screen[2] = 200;
	g_key_scene.version++;
	key_set(filter, [](obs_data_t *s) {
		obs_data_set_int(s, "key_mode", 3);
		obs_data_set_int(s, "key_color", 0xFFC828C8); // ABGR
	});
	const int looks_chosen = key_now(filter).looks;
	px = key_frames(cam, 10);
	k = key_now(filter);
	CHECK(k.r == 200 && k.g == 40 && k.b == 200 && k.looks == looks_chosen,
	      "Choose a colour uses that colour and never looks (%d, %d, %d)", k.r, k.g, k.b);
	CHECK(key_screen_alpha(px) <= 8 && key_px(px, kSubjectX, kSubjectY)[3] >= 250,
	      "and keys a magenta screen (alpha %d)", key_screen_alpha(px));

	// 10. The matte view.
	key_set(filter, [](obs_data_t *s) { obs_data_set_int(s, "view", 1); });
	px = key_frames(cam, 2);
	const uint8_t *m_sub = key_px(px, kSubjectX, kSubjectY), *m_scr = key_px(px, 10, 10);
	CHECK(m_sub[0] >= 250 && m_sub[3] == 255 && m_scr[0] <= 5 && m_scr[3] == 255,
	      "Show: the matte is white on the subject (%d) and black on the screen (%d)", m_sub[0], m_scr[0]);
	write_frame(dir + "/7_matte.rgba", px, kKeyW, kKeyH);
	key_set(filter, [](obs_data_t *s) { obs_data_set_int(s, "view", 2); });
	px = key_frames(cam, 2);
	write_frame(dir + "/8_screen_map.rgba", px, kKeyW, kKeyH);
	const uint8_t *map = key_px(px, kSubjectX, kSubjectY);
	CHECK(map[0] > 150 && map[1] < 90 && map[2] > 150,
	      "the screen colour map holds the screen's colour under the subject (%d, %d, %d)", map[0], map[1], map[2]);
	key_set(filter, [](obs_data_t *s) { obs_data_set_int(s, "view", 0); });

	// 11. Shrink and soften edges.
	px = key_frames(cam, 2);
	auto kept_count = [](const std::vector<uint8_t> &p) {
		long n = 0;
		for (size_t i = 3; i < p.size(); i += 4)
			n += p[i] > 128;
		return n;
	};
	const long base_kept = kept_count(px);
	key_set(filter, [](obs_data_t *s) { obs_data_set_double(s, "choke", 3.0); });
	const long shrunk = kept_count(key_frames(cam, 2));
	key_set(filter, [](obs_data_t *s) { obs_data_set_double(s, "choke", -3.0); });
	const long grown = kept_count(key_frames(cam, 2));
	CHECK(shrunk < base_kept - 300 && grown > base_kept + 300,
	      "Shrink edges pulls the edge in and pushes it out (%ld, %ld, %ld pixels kept)", shrunk, base_kept, grown);
	key_set(filter, [](obs_data_t *s) {
		obs_data_set_double(s, "choke", 0.0);
		obs_data_set_double(s, "feather", 0.0);
	});
	auto edge_band = [](const std::vector<uint8_t> &p) {
		long n = 0;
		for (size_t i = 3; i < p.size(); i += 4)
			n += p[i] > 10 && p[i] < 245;
		return n;
	};
	const long hard = edge_band(key_frames(cam, 2));
	key_set(filter, [](obs_data_t *s) { obs_data_set_double(s, "feather", 6.0); });
	const long soft = edge_band(key_frames(cam, 2));
	CHECK(soft > hard + 200, "Soften edges widens the soft edge (%ld pixels partly kept, %ld before)", soft, hard);

	// 12. Drawn where OBS works in linear light: the colours are the same.
	key_set(filter, [](obs_data_t *s) { obs_data_set_double(s, "feather", 0.5); });
	key_frames(cam, 2);
	const std::vector<uint8_t> plain_drawn = render(cam, kKeyW, kKeyH);
	const std::vector<uint8_t> wide_drawn = render_shown(cam, kKeyW, kKeyH);
	const uint8_t *a = key_px(plain_drawn, kSubjectX, kSubjectY), *b = key_px(wide_drawn, kSubjectX, kSubjectY);
	CHECK(std::abs(a[0] - b[0]) <= 3 && std::abs(a[1] - b[1]) <= 3 && std::abs(a[2] - b[2]) <= 3,
	      "in linear light the subject's colour is the same (%d, %d, %d against %d, %d, %d)", b[0], b[1], b[2],
	      a[0], a[1], a[2]);

	// 13. Its window: the controls by setting, the colour only for Choose a colour.
	obs_properties_destroy(props);
	props = obs_source_properties(filter);
	bool all = true;
	for (const char *name : {"key_mode", "key_color", "key_follow", "even_light", "find_now", "similarity",
				 "smoothness", "choke", "feather", "spill", "unmix", "view", "help"})
		all = all && obs_properties_get(props, name);
	CHECK(all, "the window has every control");
	obs_data_t *st = obs_source_get_settings(filter);
	obs_property_modified(obs_properties_get(props, "key_mode"), st);
	const bool colour_shown = obs_property_visible(obs_properties_get(props, "key_color"));
	obs_data_set_int(st, "key_mode", 0);
	obs_property_modified(obs_properties_get(props, "key_mode"), st);
	const bool colour_hidden = !obs_property_visible(obs_properties_get(props, "key_color"));
	CHECK(colour_shown && colour_hidden, "Colour shows only for Choose a colour");
	obs_data_release(st);
	obs_properties_destroy(props);

	obs_source_filter_remove(cam, filter);
	obs_source_release(filter);
	obs_source_release(cam);
	obs_enter_graphics();
	if (g_key_texture)
		gs_texture_destroy(g_key_texture);
	g_key_texture = nullptr;
	obs_leave_graphics();
}
