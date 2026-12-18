import 'hardware_identity.dart';
export 'hardware_identity.dart';
import 'frame_abc9.dart';
import 'device_profile.dart';
export 'device_profile.dart';

import 'dart:async';
import 'dart:convert';
import 'dart:typed_data';

import 'package:flutter/foundation.dart';
import 'package:flutter/services.dart';

String? validateDeviceSuffix(String suffix) {
  final bytes = utf8.encode(suffix);
  if (bytes.isEmpty || bytes.length > 16) {
    return '后缀需为 1–16 UTF-8 字节（中文通常每字 3 字节）';
  }
  if (suffix.runes.any(
    (c) => c < 0x20 || (c >= 0x7f && c <= 0x9f) || (c >= 0xd800 && c <= 0xdfff),
  )) {
    return '后缀不能包含控制字符';
  }
  return null;
}

const deviceSettingsMethods = {
  'refresh',
  'playAnimation',
  'listDeviceFiles',
  'refreshDeviceStorage',
  'displayDeviceFile',
  'deleteDeviceFile',
  'setDeviceFileDirectory',
  'setAutoSleep',
  'setTimedWake',
  'setWakeMinutes',
  'renameDevice',
  'syncTime',
  'remoteKey',
  'openDevicePage',
  'readPassport',
  'savePassport',
};

class DeviceInfo {
  const DeviceInfo({required this.address, required this.name});
  final String address;
  final String name;
}

/// 设备主动上报的 BLE 数据包（已剥离 0x55/通道/长度/校验和）。
class BlePacket {
  const BlePacket(this.channel, this.data);
  final int channel;
  final Uint8List data;
}

class ImportedFilm {
  const ImportedFilm({
    required this.name,
    required this.size,
    this.width,
    this.height,
    this.blePhotoCompatible,
    this.mediaDirectory,
  });
  factory ImportedFilm.fromMap(Map data) => ImportedFilm(
    name: data['name'] as String? ?? 'film',
    size: (data['size'] as num?)?.toInt() ?? 0,
    width: (data['width'] as num?)?.toInt(),
    height: (data['height'] as num?)?.toInt(),
    blePhotoCompatible: data['blePhotoCompatible'] as bool?,
    mediaDirectory: data['mediaDirectory'] as String?,
  );
  final String name;
  final int size;
  final int? width;
  final int? height;
  final bool? blePhotoCompatible;
  final String? mediaDirectory;
}

class ImportedFirmware {
  const ImportedFirmware({
    required this.name,
    required this.size,
    required this.version,
    required this.project,
    required this.elfSha256,
    required this.fileSha256,
    this.targetId,
    this.chipId,
    this.flashBytes,
    this.psramBytes,
    this.psramBus,
  });
  factory ImportedFirmware.fromMap(Map data) => ImportedFirmware(
    name: data['name'] as String? ?? 'firmware.bin',
    size: (data['size'] as num?)?.toInt() ?? 0,
    version: data['version'] as String? ?? '',
    project: data['project'] as String? ?? '',
    elfSha256: data['elfSha256'] as String? ?? '',
    fileSha256: data['fileSha256'] as String? ?? '',
    targetId: data['targetId'] as String?,
    chipId: data['chipId'] as int?,
    flashBytes: data['flashBytes'] as int?,
    psramBytes: data['psramBytes'] as int?,
    psramBus: data['psramBus'] as String?,
  );
  final String name;
  final int size;
  final String version;
  final String project;
  final String elfSha256;
  final String fileSha256;
  final String? targetId, psramBus;
  final int? chipId, flashBytes, psramBytes;
  bool matchesHardware(HardwareIdentity? hardware) =>
      hardware?.trusted == true &&
      project == 'frame_film_ark' &&
      hardware!.matchesPackage({
        'targetId': targetId,
        'chipId': chipId,
        'flashBytes': flashBytes,
        'psramBytes': psramBytes,
        'psramBus': psramBus,
      });
}

class FilmTransfer {
  const FilmTransfer({
    this.phase = 'idle',
    this.message = '选择 film 文件后开始直传',
    this.received = 0,
    this.total = 0,
    this.canCancel = false,
    this.canRetry = false,
    this.cleanupCompleted = false,
    this.success = false,
    this.kind = 'film',
    this.targetVersion,
    this.targetBuild,
    this.canConfirm = false,
    this.transport = 'wifi',
    this.attemptId,
    this.confirmation,
  });
  factory FilmTransfer.fromMap(Map data) => FilmTransfer(
    phase: data['phase'] as String? ?? 'idle',
    message: data['message'] as String? ?? '',
    received: (data['received'] as num?)?.toInt() ?? 0,
    total: (data['total'] as num?)?.toInt() ?? 0,
    canCancel: data['canCancel'] == true,
    canRetry: data['canRetry'] == true,
    cleanupCompleted: data['cleanupCompleted'] == true,
    success: data['success'] == true,
    kind: data['kind'] as String? ?? 'film',
    targetVersion: data['targetVersion'] as String?,
    targetBuild: data['targetBuild'] as String?,
    canConfirm: data['canConfirm'] == true,
    transport: data['transport'] == 'ble' ? 'ble' : 'wifi',
    attemptId: (data['attemptId'] as num?)?.toInt(),
    confirmation: data['confirmation'] as String?,
  );
  final String phase;
  final String message;
  final int received;
  final int total;
  final bool canCancel;
  final bool canRetry;
  final bool cleanupCompleted;
  final bool success;
  final String kind;
  final String? targetVersion;
  final String? targetBuild;
  final bool canConfirm;
  final String transport;
  final int? attemptId;
  final String? confirmation;
  bool get active =>
      canCancel ||
      const {
        'preparing',
        'connecting',
        'downloading',
        'sending',
        'erasing',
        'verifying',
        'restoring',
        'cancelling',
        'cleanup',
        'validating',
        'ready',
        'applying',
        'rebooting',
        'confirming',
      }.contains(phase);
  double? get progress => total > 0 ? (received / total).clamp(0.0, 1.0) : null;
}

class FirmwareDownload {
  const FirmwareDownload({
    this.phase = 'idle',
    this.received = 0,
    this.total = 0,
    this.message = '',
    this.canCancel = false,
  });
  factory FirmwareDownload.fromMap(Map d) => FirmwareDownload(
    phase: d['phase'] as String? ?? 'idle',
    received: (d['received'] as num?)?.toInt() ?? 0,
    total: (d['total'] as num?)?.toInt() ?? 0,
    message: d['message'] as String? ?? '',
    canCancel: d['canCancel'] == true,
  );
  final String phase, message;
  final int received, total;
  final bool canCancel;
  double? get progress => total > 0 ? (received / total).clamp(0.0, 1.0) : null;
}

class DeviceSnapshot {
  const DeviceSnapshot({
    this.files = const {},
    this.connected = false,
    this.abc9PreviewSupported = false,
    this.studentPassportCapabilitiesKnown = false,
    this.studentPassportSupported = false,
    this.studentColorFastSupported = false,
    this.colorPassportSupported = false,
    this.hardware,
    this.deviceId,
    this.hardwareIdentitySupported = false,
    this.hasConnectionState = true,
    this.message = '尚未连接设备',
    this.devices = const [],
    this.name,
    this.advertisedName,
    this.battery,
    this.width,
    this.height,
    this.autoSleep,
    this.timedWake,
    this.wakeMinutes,
    this.syncedAt,
    this.settingsMessage,
    this.settingsBusy = false,
    this.presentKeys = const {},
    this.passport = const {},
    this.hasPassportState = false,
    this.importedFile,
    this.importedFirmware,
    this.importing = false,
    this.transfer = const FilmTransfer(),
    this.firmwareDownload = const FirmwareDownload(),
    this.hasDownloadState = false,
    this.hasFilmState = false,
    this.hasFirmwareState = false,
    this.hasImportingState = false,
    this.hasTransferState = false,
    this.effectivePhotoTransport = 'wifi',
    this.effectiveFirmwareTransport = 'wifi',
    this.transferTransportReason,
    this.bleFirmwareAvailable = false,
    this.deviceKind = 'ark',
    this.deviceModel = 'FRAMEFILMARK',
    this.namePrefix = 'FRAMEFILMARK-',
    this.panelId = 0,
    this.pixelLayout = 'rotated',
    this.colorCount = 6,
    this.canvasWidth = 480,
    this.canvasHeight = 720,
    this.capabilities,
    this.walletSupported = false,
    this.woinkSupported = false,
    this.screenshotSupported = false,
    this.logSupported = false,
    this.catalogSupported = false,
  });

  factory DeviceSnapshot.fromMap(Map<Object?, Object?> data) {
    return DeviceSnapshot(
      files: data['files'] is Map
          ? Map<String, Object?>.from(data['files'] as Map)
          : const {},
      connected: data['connected'] == true,
      abc9PreviewSupported: data['abc9PreviewSupported'] == true,
      studentPassportCapabilitiesKnown:
          data['studentPassportCapabilitiesKnown'] == true,
      studentPassportSupported: data['studentPassportSupported'] == true,
      studentColorFastSupported: data['studentColorFastSupported'] == true,
      colorPassportSupported: data['colorPassportSupported'] == true,
      hardware: data['hardware'] is Map
          ? HardwareIdentity.fromMap(data['hardware'] as Map)
          : null,
      deviceId: data['deviceId'] as String?,
      hardwareIdentitySupported: data['hardwareIdentitySupported'] == true,
      hasConnectionState: data.containsKey('connected'),
      message: data['message'] as String? ?? '尚未连接设备',
      devices: (data['devices'] as List? ?? const []).map((value) {
        final item = value as Map;
        return DeviceInfo(
          address: item['address'] as String? ?? '',
          name: item['name'] as String? ?? '未命名设备',
        );
      }).toList(),
      name: data['name'] as String?,
      advertisedName: data['advertisedName'] as String?,
      battery: (data['battery'] as num?)?.toInt(),
      width: (data['width'] as num?)?.toInt(),
      height: (data['height'] as num?)?.toInt(),
      autoSleep: data['autoSleep'] as bool?,
      timedWake: data['timedWake'] as bool?,
      wakeMinutes: (data['wakeMinutes'] as num?)?.toInt(),
      syncedAt: (data['syncedAt'] as num?)?.toInt(),
      settingsMessage: data['settingsMessage'] as String?,
      settingsBusy: data['settingsBusy'] == true,
      presentKeys: data.keys.toSet(),
      passport: data['passport'] is Map
          ? Map<String, Object?>.from(data['passport'] as Map)
          : const {},
      hasPassportState: data.containsKey('passport'),
      importedFile: data['importedFile'] is Map
          ? ImportedFilm.fromMap(data['importedFile'] as Map)
          : null,
      importing: data['importing'] == true,
      importedFirmware: data['importedFirmware'] is Map
          ? ImportedFirmware.fromMap(data['importedFirmware'] as Map)
          : null,
      transfer: data['transfer'] is Map
          ? FilmTransfer.fromMap(data['transfer'] as Map)
          : const FilmTransfer(),
      firmwareDownload: data['firmwareDownload'] is Map
          ? FirmwareDownload.fromMap(data['firmwareDownload'] as Map)
          : const FirmwareDownload(),
      hasDownloadState: data.containsKey('firmwareDownload'),
      hasFilmState: data.containsKey('importedFile'),
      hasFirmwareState: data.containsKey('importedFirmware'),
      hasImportingState: data.containsKey('importing'),
      hasTransferState: data.containsKey('transfer'),
      effectivePhotoTransport: data['effectivePhotoTransport'] == 'ble'
          ? 'ble'
          : 'wifi',
      effectiveFirmwareTransport: data['effectiveFirmwareTransport'] == 'ble'
          ? 'ble'
          : 'wifi',
      transferTransportReason: data['transferTransportReason'] as String?,
      bleFirmwareAvailable: data['bleFirmwareAvailable'] == true,
      deviceKind: data['deviceKind'] as String? ?? _inferKind(data),
      deviceModel: data['deviceModel'] as String? ?? _inferModel(data),
      namePrefix: data['namePrefix'] as String? ?? '${data['deviceModel'] as String? ?? _inferModel(data)}-',
      panelId: (data['panelId'] as num?)?.toInt() ?? 0,
      pixelLayout: data['pixelLayout'] as String? ?? 'rotated',
      colorCount: (data['colorCount'] as num?)?.toInt() ?? 6,
      canvasWidth: (data['canvasWidth'] as num?)?.toInt() ?? 480,
      canvasHeight: (data['canvasHeight'] as num?)?.toInt() ?? 720,
      capabilities: _capabilities(data['capabilities']),
      walletSupported: data['walletSupported'] == true,
      woinkSupported: data['woinkSupported'] == true,
      screenshotSupported: data['screenshotSupported'] == true,
      logSupported: data['logSupported'] == true,
      catalogSupported: data['catalogSupported'] == true,
    );
  }

  static Uint8List? _capabilities(Object? raw) {
    if (raw is Uint8List) return raw;
    if (raw is List) return Uint8List.fromList(raw.whereType<num>().map((e) => e.toInt()).toList());
    return null;
  }

  static String _inferModel(Map<Object?, Object?> data) {
    final name = ((data['advertisedName'] ?? data['name']) as String? ?? '').toUpperCase();
    if (name.startsWith('FRAMEFILMARK')) return 'FRAMEFILMARK';
    if (name.startsWith('FRAMEFILMMAX')) return 'FRAMEFILMMAX';
    if (name.startsWith('FRAMEFILMPRO')) return 'FRAMEFILMPRO';
    if (name.startsWith('FRAMEFILM')) return 'FRAMEFILM';
    return 'FRAMEFILMARK';
  }

  static String _inferKind(Map<Object?, Object?> data) {
    final model = _inferModel(data);
    return model == 'FRAMEFILMARK' ? 'ark' : (data['advertisedName'] != null || data['name'] != null ? 'classic' : 'ark');
  }

  final Map<String, Object?> files;
  final bool connected;
  final bool abc9PreviewSupported;
  final bool studentPassportCapabilitiesKnown;
  final bool studentPassportSupported, studentColorFastSupported, colorPassportSupported;
  final HardwareIdentity? hardware;
  final String? deviceId;
  final bool hardwareIdentitySupported;
  final bool hasConnectionState;
  final String message;
  final List<DeviceInfo> devices;
  final String? name;
  final String? advertisedName;
  final int? battery;
  final int? width;
  final int? height;
  final bool? autoSleep;
  final bool? timedWake;
  final int? wakeMinutes;
  final int? syncedAt;
  final String? settingsMessage;
  final bool settingsBusy;
  final Set<Object?> presentKeys;
  final Map<String, Object?> passport;
  final bool hasPassportState;
  bool get passportBusy =>
      const {'reading', 'sending', 'verifying'}.contains(passport['phase']);
  final ImportedFilm? importedFile;
  final ImportedFirmware? importedFirmware;
  final bool importing;
  final FilmTransfer transfer;
  final FirmwareDownload firmwareDownload;
  final bool hasDownloadState;
  final bool hasFilmState;
  final bool hasFirmwareState;
  final bool hasImportingState;
  final bool hasTransferState;
  final String effectivePhotoTransport, effectiveFirmwareTransport;
  final String? transferTransportReason;
  final bool bleFirmwareAvailable;
  final String deviceKind, deviceModel, namePrefix, pixelLayout;
  final int panelId, colorCount, canvasWidth, canvasHeight;
  final Uint8List? capabilities;
  final bool walletSupported, woinkSupported, screenshotSupported;
  final bool logSupported, catalogSupported;

  bool get isArk => deviceKind == 'ark';
  bool get isClassic => deviceKind == 'classic';
  DeviceProfile get profile => DeviceProfile(
    kind: deviceKind,
    model: deviceModel,
    namePrefix: namePrefix,
    canvasWidth: canvasWidth,
    canvasHeight: canvasHeight,
    pixelLayout: pixelLayout,
    colorCount: colorCount,
    panelId: panelId,
  );

  DeviceSnapshot retainingTransfer(DeviceSnapshot previous) {
    final keepConnected = hasConnectionState ? connected : previous.connected;
    final sameDevice = deviceId == null || deviceId == previous.deviceId;
    final studentCapabilitiesKnown = keepConnected &&
        (presentKeys.contains('studentPassportCapabilitiesKnown') || !sameDevice
            ? studentPassportCapabilitiesKnown
            : studentPassportCapabilitiesKnown ||
                  previous.studentPassportCapabilitiesKnown);
    return DeviceSnapshot(
      firmwareDownload: hasDownloadState || firmwareDownload.phase != 'idle'
          ? firmwareDownload
          : previous.firmwareDownload,
      passport: hasPassportState ? passport : previous.passport,
      hasPassportState: true,
      files: !keepConnected
          ? const {}
          : (presentKeys.contains('files') || files.isNotEmpty)
          ? files
          : previous.files,
      connected: keepConnected,
      deviceId: !keepConnected ? null : deviceId ?? previous.deviceId,
      hardwareIdentitySupported:
          keepConnected &&
          (presentKeys.contains('hardwareIdentitySupported')
              ? hardwareIdentitySupported
              : hardwareIdentitySupported ||
                    previous.hardwareIdentitySupported),
      hardware: !keepConnected
          ? null
          : presentKeys.contains('hardware')
          ? hardware
          : hardware ?? previous.hardware,
      abc9PreviewSupported:
          keepConnected &&
          (presentKeys.contains('abc9PreviewSupported')
              ? abc9PreviewSupported
              : abc9PreviewSupported || previous.abc9PreviewSupported),
      studentPassportCapabilitiesKnown: studentCapabilitiesKnown,
      studentPassportSupported:
          studentCapabilitiesKnown &&
          (presentKeys.contains('studentPassportSupported') || !sameDevice
              ? studentPassportSupported
              : studentPassportSupported || previous.studentPassportSupported),
      studentColorFastSupported:
          studentCapabilitiesKnown &&
          (presentKeys.contains('studentColorFastSupported') || !sameDevice
              ? studentColorFastSupported
              : studentColorFastSupported || previous.studentColorFastSupported),
      colorPassportSupported:
          keepConnected &&
          (presentKeys.contains('colorPassportSupported') || !sameDevice
              ? colorPassportSupported
              : colorPassportSupported || previous.colorPassportSupported),
      advertisedName: !keepConnected
          ? null
          : presentKeys.contains('advertisedName')
          ? advertisedName
          : advertisedName ?? previous.advertisedName,
      message: message,
      devices: devices,
      effectivePhotoTransport: !keepConnected
          ? 'wifi'
          : presentKeys.contains('effectivePhotoTransport')
          ? effectivePhotoTransport
          : previous.effectivePhotoTransport,
      effectiveFirmwareTransport: !keepConnected
          ? 'wifi'
          : presentKeys.contains('effectiveFirmwareTransport')
          ? effectiveFirmwareTransport
          : previous.effectiveFirmwareTransport,
      transferTransportReason: !keepConnected
          ? null
          : presentKeys.contains('transferTransportReason')
          ? transferTransportReason
          : previous.transferTransportReason,
      bleFirmwareAvailable:
          keepConnected &&
          (presentKeys.contains('bleFirmwareAvailable')
              ? bleFirmwareAvailable
              : previous.bleFirmwareAvailable),
      name: !keepConnected
          ? null
          : presentKeys.contains('name')
          ? name
          : name ?? previous.name,
      battery: !keepConnected
          ? null
          : presentKeys.contains('battery')
          ? battery
          : battery ?? previous.battery,
      width: !keepConnected
          ? null
          : presentKeys.contains('width')
          ? width
          : width ?? previous.width,
      height: !keepConnected
          ? null
          : presentKeys.contains('height')
          ? height
          : height ?? previous.height,
      settingsBusy:
          keepConnected &&
          (presentKeys.contains('settingsBusy')
              ? settingsBusy
              : settingsBusy || previous.settingsBusy),
      autoSleep: !keepConnected
          ? null
          : presentKeys.contains('autoSleep')
          ? autoSleep
          : autoSleep ?? previous.autoSleep,
      timedWake: !keepConnected
          ? null
          : presentKeys.contains('timedWake')
          ? timedWake
          : timedWake ?? previous.timedWake,
      wakeMinutes: !keepConnected
          ? null
          : presentKeys.contains('wakeMinutes')
          ? wakeMinutes
          : wakeMinutes ?? previous.wakeMinutes,
      syncedAt: !keepConnected
          ? null
          : presentKeys.contains('syncedAt')
          ? syncedAt
          : syncedAt ?? previous.syncedAt,
      settingsMessage: !keepConnected
          ? null
          : presentKeys.contains('settingsMessage')
          ? settingsMessage
          : settingsMessage ?? previous.settingsMessage,
      importedFile: hasFilmState || importedFile != null
          ? importedFile
          : previous.importedFile,
      importing: hasImportingState || importing
          ? importing
          : previous.importing,
      importedFirmware: hasFirmwareState || importedFirmware != null
          ? importedFirmware
          : previous.importedFirmware,
      transfer: hasTransferState || transfer.phase != 'idle'
          ? transfer
          : previous.transfer,
      deviceKind: presentKeys.contains('deviceKind')
          ? deviceKind
          : previous.deviceKind,
      deviceModel: presentKeys.contains('deviceModel')
          ? deviceModel
          : previous.deviceModel,
      namePrefix: presentKeys.contains('namePrefix')
          ? namePrefix
          : previous.namePrefix,
      panelId: presentKeys.contains('panelId') ? panelId : previous.panelId,
      pixelLayout: presentKeys.contains('pixelLayout')
          ? pixelLayout
          : previous.pixelLayout,
      colorCount: presentKeys.contains('colorCount')
          ? colorCount
          : previous.colorCount,
      canvasWidth: presentKeys.contains('canvasWidth')
          ? canvasWidth
          : previous.canvasWidth,
      canvasHeight: presentKeys.contains('canvasHeight')
          ? canvasHeight
          : previous.canvasHeight,
      capabilities: presentKeys.contains('capabilities')
          ? capabilities
          : previous.capabilities,
      walletSupported: presentKeys.contains('walletSupported')
          ? walletSupported
          : previous.walletSupported,
      woinkSupported: presentKeys.contains('woinkSupported')
          ? woinkSupported
          : previous.woinkSupported,
      screenshotSupported: presentKeys.contains('screenshotSupported')
          ? screenshotSupported
          : previous.screenshotSupported,
      logSupported: presentKeys.contains('logSupported')
          ? logSupported
          : previous.logSupported,
      catalogSupported: presentKeys.contains('catalogSupported')
          ? catalogSupported
          : previous.catalogSupported,
    );
  }
}

abstract class DeviceGateway {
  bool get supported;
  Stream<DeviceSnapshot> get snapshots;
  Future<void> invoke(String method, [Map<String, Object?>? arguments]);

  /// 需要返回值的方法调用；默认实现退化为 invoke 并返回 null。
  Future<Object?> call(String method, [Map<String, Object?>? arguments]) async {
    await invoke(method, arguments);
    return null;
  }

  /// 设备主动上报的 BLE 数据包流。
  Stream<BlePacket> get packets => const Stream.empty();
}

class PlatformDeviceGateway implements DeviceGateway {
  static const _methods = MethodChannel('org.framefilm.ark/methods');
  static const _events = EventChannel('org.framefilm.ark/events');
  static const _packets = EventChannel('org.framefilm.ark/packets');

  @override
  bool get supported =>
      !kIsWeb && defaultTargetPlatform == TargetPlatform.android;

  @override
  Stream<DeviceSnapshot> get snapshots => supported
      ? _events.receiveBroadcastStream().map(
          (event) => DeviceSnapshot.fromMap(event as Map<Object?, Object?>),
        )
      : const Stream.empty();

  @override
  Stream<BlePacket> get packets => supported
      ? _packets.receiveBroadcastStream().map((event) {
          final map = event as Map;
          final raw = map['data'];
          final data = raw is Uint8List
              ? raw
              : Uint8List.fromList(
                  (raw as List? ?? const []).whereType<num>().map((e) => e.toInt()).toList(),
                );
          return BlePacket((map['channel'] as num?)?.toInt() ?? 0, data);
        })
      : const Stream.empty();

  @override
  Future<void> invoke(String method, [Map<String, Object?>? arguments]) async {
    if (supported) await _methods.invokeMethod<Object?>(method, arguments);
  }

  @override
  Future<Object?> call(String method, [Map<String, Object?>? arguments]) async {
    if (!supported) return null;
    return _methods.invokeMethod<Object?>(method, arguments);
  }
}

class DeviceController extends ChangeNotifier {
  DeviceController(this.gateway) {
    if (gateway.supported) {
      _subscription = gateway.snapshots.listen(
        (value) {
          if (_disposed) return;
          final wasConnected = snapshot.connected;
          final previousDeviceId = snapshot.deviceId;
          final wasTransferring = snapshot.transfer.active;
          snapshot = value.retainingTransfer(snapshot);
          if (snapshot.connected != wasConnected ||
              snapshot.deviceId != previousDeviceId) {
            _connectionSession++;
            _legacyHardwareTarget = null;
            automaticFilesPending = snapshot.connected;
            automaticFilesLoading = false;
            automaticFilesFailed = false;
            _automaticFilesInitialized = false;
          }
          if (snapshot.hardware?.trusted == true ||
              snapshot.hardwareIdentitySupported) {
            _legacyHardwareTarget = null;
          }
          if (wasTransferring &&
              !snapshot.transfer.active &&
              snapshot.transfer.success &&
              snapshot.connected) {
            automaticFilesPending = true;
          }
          // Android announces the connection before starting its settings read.
          // Wait for that initialization, or an already initialized snapshot.
          _automaticFilesInitialized =
              _automaticFilesInitialized ||
              snapshot.settingsBusy ||
              ((snapshot.width ?? 0) > 0 && (snapshot.height ?? 0) > 0);
          notifyListeners();
          _scheduleAutomaticFiles();
        },
        onError: (Object error) {
          errorMessage = '蓝牙状态读取失败：$error';
          notifyListeners();
        },
      );
      unawaited(command('snapshot'));
    }
  }

  final DeviceGateway gateway;
  DeviceSnapshot snapshot = const DeviceSnapshot();
  String? errorMessage;
  bool busy = false;
  bool _disposed = false;
  int _connectionSession = 0;
  int get connectionSession => _connectionSession;
  HardwareIdentity? _legacyHardwareTarget;
  HardwareIdentity? get legacyHardwareTarget => _legacyHardwareTarget;
  bool get canSelectLegacyHardware =>
      snapshot.connected &&
      snapshot.hardware?.trusted != true &&
      !snapshot.hardwareIdentitySupported;
  HardwareIdentity? get firmwareTarget => snapshot.hardware?.trusted == true
      ? snapshot.hardware
      : canSelectLegacyHardware
      ? _legacyHardwareTarget
      : null;

  void selectLegacyHardware(String targetId) {
    if (!canSelectLegacyHardware || !canEditSettings) return;
    final target = HardwareIdentity.target(targetId);
    if (target == null) return;
    _legacyHardwareTarget = target;
    errorMessage = null;
    notifyListeners();
  }

  bool _automaticFilesScheduled = false;
  bool _automaticFilesInitialized = false;
  bool automaticFilesPending = false;
  bool automaticFilesLoading = false;
  bool automaticFilesFailed = false;
  StreamSubscription<DeviceSnapshot>? _subscription;

  void _scheduleAutomaticFiles() {
    if (_disposed || _automaticFilesScheduled || !automaticFilesPending) return;
    _automaticFilesScheduled = true;
    scheduleMicrotask(() async {
      _automaticFilesScheduled = false;
      if (_disposed ||
          !automaticFilesPending ||
          !_automaticFilesInitialized ||
          !canEditSettings) {
        return;
      }
      final session = _connectionSession;
      automaticFilesPending = false;
      automaticFilesLoading = true;
      await command('listDeviceFiles');
      if (_disposed || session != _connectionSession) return;
      automaticFilesLoading = false;
      automaticFilesFailed = snapshot.files['loaded'] != true;
      notifyListeners();
    });
  }

  DeviceProfile get profile => snapshot.profile;

  /// 低层 BLE 请求/响应（供钱包、喔INK、系统设置 TLV 等扩展命令使用）。
  Future<Uint8List> bleRequest(
    int channel, {
    Uint8List? payload,
    int timeoutMs = 7000,
  }) async {
    final result = await gateway.call('bleRequest', {
      'channel': channel,
      'payload': payload ?? Uint8List(0),
      'timeoutMs': timeoutMs,
    });
    if (result is Uint8List) return result;
    if (result is List) {
      return Uint8List.fromList(result.whereType<num>().map((e) => e.toInt()).toList());
    }
    return Uint8List(0);
  }

  /// 低层 BLE 无回包写入（数据分块用）。
  Future<void> bleWrite(int channel, Uint8List payload) async {
    await gateway.call('bleWrite', {'channel': channel, 'payload': payload});
  }

  bool get canImportFilm =>
      gateway.supported &&
      !busy &&
      !snapshot.settingsBusy &&
      !snapshot.passportBusy &&
      !snapshot.importing &&
      !snapshot.firmwareDownload.canCancel &&
      !snapshot.transfer.active &&
      !snapshot.transfer.canConfirm &&
      (!snapshot.transfer.canRetry || snapshot.transfer.cleanupCompleted);

  bool get canEditSettings =>
      gateway.supported &&
      snapshot.connected &&
      !busy &&
      !snapshot.settingsBusy &&
      !snapshot.passportBusy &&
      !snapshot.importing &&
      !snapshot.firmwareDownload.canCancel &&
      !snapshot.transfer.active &&
      !snapshot.transfer.canConfirm &&
      (!snapshot.transfer.canRetry || snapshot.transfer.cleanupCompleted);

  Future<void> command(String method, [Map<String, Object?>? arguments]) async {
    if (_disposed) return;
    if (method == 'importGeneratedFilm' && !canImportFilm) return;
    if (method == 'importGeneratedFilm' && arguments?['bytes'] is Uint8List) {
      final bytes = arguments!['bytes'] as Uint8List;
      if (isAbc9Film(bytes)) {
        validateAbc9Film(bytes);
        if (!snapshot.connected || !snapshot.abc9PreviewSupported) {
          throw StateError('当前设备未声明 ABC9 实验预览能力；可本地预览或导出');
        }
      }
    }
    // A failed WiFi passport job may need retry to settle its previous network.
    // Do not use canEditSettings here: it intentionally blocks unclean transfers.
    if (method == 'retryPassport' &&
        (!snapshot.connected ||
            snapshot.passport['canRetry'] != true ||
            snapshot.settingsBusy ||
            snapshot.importing ||
            snapshot.firmwareDownload.canCancel ||
            snapshot.transfer.active ||
            snapshot.transfer.canConfirm)) {
      return;
    }
    if (deviceSettingsMethods.contains(method) && !canEditSettings) return;
    final cancellingPassport = method == 'cancelPassport';
    if (snapshot.passportBusy && method != 'snapshot' && !cancellingPassport) {
      return;
    }
    if (cancellingPassport && snapshot.passport['canCancel'] != true) return;
    final cancellingDownload = method == 'cancelFirmwareDownload';
    final cancelling =
        method == 'cancelTransfer' || cancellingDownload || cancellingPassport;
    if (!gateway.supported || (busy && !cancelling)) return;
    final reconnectingBle =
        (snapshot.transfer.kind == 'film' ||
            snapshot.transfer.transport == 'ble') &&
        !snapshot.transfer.active &&
        const {'scan', 'connect', 'disconnect'}.contains(method);
    if ((snapshot.transfer.active || snapshot.transfer.canConfirm) &&
        !reconnectingBle &&
        const {
          'pickFilm',
          'clearFilm',
          'connect',
          'disconnect',
          'scan',
          'startTransfer',
          'pickFirmware',
          'downloadFirmware',
          'clearFirmware',
          'startFirmwareTransfer',
        }.contains(method)) {
      return;
    }
    if (snapshot.importing &&
        const {
          'pickFilm',
          'clearFilm',
          'startTransfer',
          'retryTransfer',
          'pickFirmware',
          'downloadFirmware',
          'clearFirmware',
          'startFirmwareTransfer',
        }.contains(method)) {
      return;
    }
    if (method == 'startTransfer' &&
        (snapshot.importedFile == null || !snapshot.connected)) {
      return;
    }
    if (method == 'startFirmwareTransfer' &&
        (snapshot.importedFirmware == null || !snapshot.connected)) {
      return;
    }
    if (snapshot.transfer.canRetry &&
        !snapshot.transfer.cleanupCompleted &&
        const {
          'pickFilm',
          'clearFilm',
          'startTransfer',
          'pickFirmware',
          'downloadFirmware',
          'clearFirmware',
          'startFirmwareTransfer',
        }.contains(method)) {
      return;
    }
    if (method == 'retryTransfer' &&
        (!snapshot.transfer.canRetry ||
            snapshot.transfer.active ||
            (snapshot.transfer.kind == 'firmware'
                ? snapshot.importedFirmware == null
                : snapshot.importedFile == null) ||
            !snapshot.connected)) {
      return;
    }
    if ((method == 'confirmFirmwareTransfer' || method == 'confirmTransfer') &&
        (!snapshot.transfer.canConfirm || snapshot.transfer.active)) {
      return;
    }
    if (cancellingDownload && !snapshot.firmwareDownload.canCancel) return;
    if (cancelling &&
        !cancellingDownload &&
        !cancellingPassport &&
        !snapshot.transfer.canCancel) {
      return;
    }
    if (method == 'listDeviceFiles') {
      automaticFilesPending = false;
      automaticFilesFailed = false;
    }
    if (!cancelling) busy = true;
    errorMessage = null;
    notifyListeners();
    try {
      if (method == 'downloadFirmware' ||
          method == 'startFirmwareTransfer' ||
          (method == 'retryTransfer' && snapshot.transfer.kind == 'firmware')) {
        final hardware = firmwareTarget;
        if (!snapshot.connected || hardware == null) {
          throw StateError(HardwareIdentity.unavailableMessage);
        }
        final legacy = snapshot.hardware?.trusted != true;
        if (legacy && arguments?['legacyHardwareTarget'] != hardware.targetId) {
          throw StateError('首次升级需要确认实物配置与所选 ${hardware.label} 一致');
        }
        if (!legacy && arguments?['legacyHardwareTarget'] != null) {
          throw StateError('当前设备已提供硬件身份，请按设备型号升级');
        }
        if (method == 'downloadFirmware') {
          if (arguments == null || !hardware.matchesPackage(arguments)) {
            throw StateError('所选固件与当前设备型号不匹配，请重新检查发布');
          }
        } else if (snapshot.importedFirmware?.matchesHardware(hardware) !=
            true) {
          throw StateError('固件目标与当前设备不匹配，请选择 ${hardware.label} 对应的固件');
        }
      }
      await gateway.invoke(method, arguments);
    } catch (error) {
      errorMessage = '操作未完成：$error';
    } finally {
      if (!cancelling) busy = false;
      if (!_disposed) notifyListeners();
      _scheduleAutomaticFiles();
    }
  }

  @override
  void dispose() {
    _disposed = true;
    unawaited(_subscription?.cancel());
    super.dispose();
  }
}
