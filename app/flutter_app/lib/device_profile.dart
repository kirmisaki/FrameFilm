/// 当前连接设备的转换参数（经典三机型 / 通行证版 Ark）。
class DeviceProfile {
  const DeviceProfile({
    this.kind = 'ark',
    this.model = 'FRAMEFILMARK',
    this.namePrefix = 'FRAMEFILMARK-',
    this.canvasWidth = 480,
    this.canvasHeight = 720,
    this.pixelLayout = 'rotated',
    this.colorCount = 6,
    this.panelId = 0,
  });

  final String kind, model, namePrefix, pixelLayout;
  final int canvasWidth, canvasHeight, colorCount, panelId;

  bool get isArk => kind == 'ark';
  bool get isClassic => kind == 'classic';
  int get maxSuffixBytes {
    final bytes = namePrefix.length;
    final limit = 29 - bytes;
    return limit < 16 ? limit : 16;
  }

  String get displayName => switch (model) {
    'FRAMEFILM' => 'FrameFilm',
    'FRAMEFILMPRO' => 'FrameFilm Pro',
    'FRAMEFILMMAX' => 'FrameFilm Max',
    'FRAMEFILMARK' => 'FrameFilm Ark',
    _ => model,
  };

  /// 经典机型使用设备面板尺寸与排布；Ark 沿用既有 480×720 rotated 逻辑画布。
  static const ark = DeviceProfile();
}
