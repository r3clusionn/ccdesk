namespace plat {
int record_main(const char* path) {
  std::string err;
  auto mic = Mic::open("default", 16000, err);
  if (!mic) return fprintf(stderr, "%s\n", err.c_str()), 1;
  std::atomic<bool> stop{false};
  std::thread t([&] {
    char c;
    while (fread(&c, 1, 1, stdin) == 1) {}
    stop = true;
  });
  std::vector<int16_t> all, buf(1600);
  while (!stop && all.size() < 16000u * 60 * 30) {
    int n = mic->read(buf.data(), (int)buf.size());
    if (n > 0) all.insert(all.end(), buf.begin(), buf.begin() + n);
  }
  FILE* f = fopen(path, "wb");
  if (f) {
    auto u32 = [&](uint32_t v) { fwrite(&v, 4, 1, f); };
    auto u16 = [&](uint16_t v) { fwrite(&v, 2, 1, f); };
    uint32_t b = (uint32_t)all.size() * 2;
    fwrite("RIFF", 4, 1, f), u32(36 + b), fwrite("WAVEfmt ", 8, 1, f), u32(16), u16(1), u16(1), u32(16000), u32(32000), u16(2), u16(16);
    fwrite("data", 4, 1, f), u32(b), fwrite(all.data(), 2, all.size(), f);
    fclose(f);
  }
  fflush(nullptr);
  _exit(f ? 0 : 1);  // the stdin thread may still be waiting
}
}  // namespace plat
