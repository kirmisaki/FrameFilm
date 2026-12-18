import 'dart:async';
import 'dart:convert';
import 'dart:math' as math;
import 'dart:typed_data';
import 'dart:ui' as ui;

import 'package:flutter/gestures.dart';
import 'package:flutter/material.dart';
import 'package:flutter/services.dart';

import 'device_gateway.dart';
import 'frame_media.dart';
import 'image_resampling.dart';
import 'wallet_codec.dart';
import 'workbench_widgets.dart';

/// NFC 卡包页（仅 Ark n16r8 通行证版）。
///
/// 协议移植自 tools/ForFilm/js/nfc-wallet.js：
/// 0x66 卡库管理（列表/选中/删除/改名）、0x63~0x65 建卡、0x67~0x69 封面。
class WalletPage extends StatefulWidget {
  const WalletPage({super.key, required this.controller});

  final DeviceController controller;

  @override
  State<WalletPage> createState() => _WalletPageState();
}

class _WalletPageState extends State<WalletPage> {
  final List<WalletCard> _cards = [];
  int _currentIndex = 0;
  bool _busy = false;
  String _status = '连接 Ark 后读取设备卡包。';

  bool _lastReady = false;
  String? _lastDeviceId;
  bool _pendingAutoRefresh = false;

  @override
  void initState() {
    super.initState();
    widget.controller.addListener(_onControllerChanged);
    final snapshot = widget.controller.snapshot;
    _lastReady = snapshot.connected && snapshot.walletSupported;
    _lastDeviceId = snapshot.deviceId;
    if (_lastReady) {
      WidgetsBinding.instance.addPostFrameCallback((_) {
        if (mounted) unawaited(_refresh());
      });
    }
  }

  @override
  void didUpdateWidget(covariant WalletPage oldWidget) {
    super.didUpdateWidget(oldWidget);
    if (oldWidget.controller != widget.controller) {
      oldWidget.controller.removeListener(_onControllerChanged);
      widget.controller.addListener(_onControllerChanged);
      _lastReady = false;
      _lastDeviceId = null;
      WidgetsBinding.instance.addPostFrameCallback((_) {
        if (mounted) _onControllerChanged();
      });
    }
  }

  @override
  void dispose() {
    widget.controller.removeListener(_onControllerChanged);
    super.dispose();
  }

  /// 未连接 / 不支持卡包时的提示；null 表示可操作。
  String? _notReadyMessage() {
    final snapshot = widget.controller.snapshot;
    if (!snapshot.connected) return '请先连接 Ark（n16r8）。';
    if (!snapshot.walletSupported) {
      return '当前设备不支持 NFC 卡包（需 n16r8 通行证版且开启 NFC）';
    }
    return null;
  }

  void _onControllerChanged() {
    if (!mounted) return;
    final snapshot = widget.controller.snapshot;
    final ready = snapshot.connected && snapshot.walletSupported;
    final deviceChanged = snapshot.deviceId != _lastDeviceId;
    final becameReady = ready && (!_lastReady || deviceChanged);
    _lastReady = ready;
    _lastDeviceId = snapshot.deviceId;
    final notReady = _notReadyMessage();
    if (notReady != null && !_busy) {
      _status = notReady;
    }
    setState(() {});
    if (becameReady) {
      if (_busy) {
        _pendingAutoRefresh = true;
      } else {
        unawaited(_refresh());
      }
    }
  }

  void _runPendingAutoRefresh() {
    if (!mounted || !_pendingAutoRefresh || _busy) return;
    _pendingAutoRefresh = false;
    unawaited(_refresh());
  }

  bool _beginOperation(String status) {
    if (!mounted) return false;
    final notReady = _notReadyMessage();
    if (notReady != null) {
      setState(() => _status = notReady);
      return false;
    }
    if (_busy) return false;
    setState(() {
      _busy = true;
      _status = status;
    });
    return true;
  }

  void _finishOperation() {
    if (!mounted) return;
    setState(() => _busy = false);
    _runPendingAutoRefresh();
  }

  void _toast(String text, {bool error = false}) {
    if (!mounted) return;
    final messenger = ScaffoldMessenger.maybeOf(context);
    if (messenger == null) return;
    final theme = Theme.of(context);
    messenger.clearSnackBars();
    messenger.showSnackBar(
      SnackBar(
        duration: const Duration(milliseconds: 3200),
        content: Row(
          children: [
            Icon(
              error ? Icons.error_outline : Icons.check_circle_outline,
              size: 18,
              color: error
                  ? theme.colorScheme.error
                  : theme.colorScheme.secondary,
            ),
            const SizedBox(width: 8),
            Expanded(child: Text(text)),
          ],
        ),
      ),
    );
  }

  String _errorText(Object error) {
    if (error is WalletException) return error.message;
    if (error is PlatformException) return error.message ?? error.code;
    final text = error.toString();
    return text.startsWith('Exception: ') ? text.substring(11) : text;
  }

  Future<Uint8List> _walletCtrl(Uint8List payload) async {
    final rsp = await widget.controller.bleRequest(
      walletChWalletCtrl,
      payload: payload,
      timeoutMs: 10000,
    );
    if (rsp.isEmpty) throw const WalletException('卡包无响应');
    if (rsp[0] != 0) {
      throw WalletException('卡包错误：${walletStatusText(rsp[0])}');
    }
    return rsp;
  }

  /// 读取完整卡包（调用方已持有 _busy 锁）。
  Future<void> _refreshLocked() async {
    final all = <WalletCard>[];
    var current = 0;
    var total = 0;
    var start = 0;
    for (var guard = 0; guard < 256; guard++) {
      final rsp = await _walletCtrl(Uint8List.fromList([0x00, start & 0xFF]));
      if (rsp.length < 5) throw const WalletException('卡包回复格式无效');
      total = rsp[1];
      current = rsp[2];
      final page = parseWalletListPage(rsp);
      all.addAll(page.cards);
      if (page.count == 0) break;
      start += page.count;
      if (start >= total) break;
    }
    if (!mounted) return;
    setState(() {
      _cards
        ..clear()
        ..addAll(all);
      _currentIndex = current;
      _status = '卡包已刷新 · ${all.length} 张卡';
    });
  }

  Future<void> _refreshWithinOperation() async {
    try {
      await _refreshLocked();
    } catch (e) {
      if (mounted) setState(() => _status = '刷新失败：${_errorText(e)}');
    }
  }

  Future<void> _refresh() async {
    if (!mounted) return;
    final notReady = _notReadyMessage();
    if (notReady != null) {
      setState(() => _status = notReady);
      return;
    }
    if (_busy) return;
    _pendingAutoRefresh = false;
    setState(() {
      _busy = true;
      _status = '正在读取卡包…';
    });
    try {
      await _refreshLocked();
    } catch (e) {
      if (mounted) setState(() => _status = '刷新失败：${_errorText(e)}');
    } finally {
      _finishOperation();
    }
  }

  Future<void> _selectCard(WalletCard card) async {
    if (!_beginOperation('正在切换当前卡…')) return;
    try {
      await _walletCtrl(Uint8List.fromList([0x01, card.id & 0xFF]));
      if (!mounted) return;
      _toast('已切换当前卡');
      await _refreshWithinOperation();
    } catch (e) {
      _fail('选中失败：${_errorText(e)}');
    } finally {
      _finishOperation();
    }
  }

  Future<void> _deleteCard(WalletCard card) async {
    if (_notReadyMessage() != null || _busy) return;
    final confirmed = await showDialog<bool>(
      context: context,
      builder: (context) => AlertDialog(
        title: const Text('删除卡片'),
        content: const Text('删除这张卡？设备上的封面也会删除。'),
        actions: [
          TextButton(
            onPressed: () => Navigator.of(context).pop(false),
            child: const Text('取消'),
          ),
          FilledButton(
            onPressed: () => Navigator.of(context).pop(true),
            child: const Text('删除'),
          ),
        ],
      ),
    );
    if (confirmed != true || !mounted) return;
    if (!_beginOperation('正在删除卡片…')) return;
    try {
      await _walletCtrl(Uint8List.fromList([0x02, card.id & 0xFF]));
      if (!mounted) return;
      _toast('已删除卡片');
      await _refreshWithinOperation();
    } catch (e) {
      _fail('删除失败：${_errorText(e)}');
    } finally {
      _finishOperation();
    }
  }

  Future<void> _renameCard(WalletCard card) async {
    if (_notReadyMessage() != null || _busy) return;
    final input = await _promptRename(card);
    if (input == null || !mounted) return;
    final name = input.trim();
    if (name.isEmpty) {
      setState(() => _status = '名称不能为空');
      return;
    }
    final bytes = Uint8List.fromList(utf8.encode(name));
    if (bytes.length > 23) {
      setState(() => _status = '名称最多 23 字节');
      return;
    }
    if (!_beginOperation('正在重命名卡片…')) return;
    try {
      await _walletCtrl(buildRenamePayload(card.id, bytes));
      if (!mounted) return;
      _toast('卡片已改名');
      await _refreshWithinOperation();
    } catch (e) {
      _fail('重命名失败：${_errorText(e)}');
    } finally {
      _finishOperation();
    }
  }

  Future<String?> _promptRename(WalletCard card) async {
    final controller = TextEditingController(text: card.name);
    try {
      return await showDialog<String>(
        context: context,
        builder: (context) => AlertDialog(
          title: const Text('重命名卡片'),
          content: SizedBox(
            width: 320,
            child: TextField(
              controller: controller,
              autofocus: true,
              maxLength: 23,
              decoration: const InputDecoration(
                labelText: '新的卡片名称（1~23 字节）',
                counterText: '',
              ),
              onSubmitted: (value) => Navigator.of(context).pop(value),
            ),
          ),
          actions: [
            TextButton(
              onPressed: () => Navigator.of(context).pop(),
              child: const Text('取消'),
            ),
            FilledButton(
              onPressed: () => Navigator.of(context).pop(controller.text),
              child: const Text('确定'),
            ),
          ],
        ),
      );
    } finally {
      controller.dispose();
    }
  }

  void _fail(String message) {
    if (!mounted) return;
    setState(() => _status = message);
    _toast(message, error: true);
  }

  Future<void> _openCreateDialog() async {
    if (_notReadyMessage() != null || _busy) return;
    final created = await showDialog<bool>(
      context: context,
      barrierDismissible: false,
      builder: (_) => _CreateCardDialog(onCreate: _handleCreateCard),
    );
    if (created == true && mounted) {
      _toast('创建成功 · 已选中新卡');
    }
  }

  Future<String?> _handleCreateCard(
    _CreateCardRequest request,
    void Function(String status) onProgress,
  ) async {
    final kindLabel = walletKindName(request.kind);
    if (!_beginOperation('正在创建 $kindLabel…')) {
      return _notReadyMessage() ?? '正在执行其他操作，请稍候';
    }
    String? error;
    try {
      final nameBytes = Uint8List.fromList(utf8.encode(request.name));
      final begin = buildCardBeginPayload(
        kind: request.kind,
        uid: request.uid,
        nameBytes: nameBytes,
        content: request.content,
      );
      var rsp = await widget.controller.bleRequest(
        walletChCardBegin,
        payload: begin,
        timeoutMs: 10000,
      );
      if (rsp.isEmpty || rsp[0] != 0) {
        throw WalletException(
          '开始失败：${walletStatusText(rsp.isEmpty ? 0xFF : rsp[0])}',
        );
      }
      for (
        var off = 0;
        off < request.content.length;
        off += walletChunkSize
      ) {
        final end = math.min(off + walletChunkSize, request.content.length);
        final frame = buildDataFrame(
          off,
          Uint8List.sublistView(request.content, off, end),
        );
        final dataRsp = await widget.controller.bleRequest(
          walletChCardData,
          payload: frame,
          timeoutMs: 10000,
        );
        if (dataRsp.isEmpty || dataRsp[0] != 0) {
          throw WalletException(
            '数据失败：${walletStatusText(dataRsp.isEmpty ? 0xFF : dataRsp[0])}',
          );
        }
      }
      rsp = await widget.controller.bleRequest(
        walletChCardCommit,
        payload: Uint8List(0),
        timeoutMs: 10000,
      );
      if (rsp.isEmpty || rsp[0] != 0) {
        throw WalletException(
          '提交失败：${walletStatusText(rsp.isEmpty ? 0xFF : rsp[0])}',
        );
      }
      final cardId = rsp.length > 1 ? rsp[1] : 0;
      final cover = request.coverPayload;
      if (cover != null) {
        if (mounted) setState(() => _status = '卡片已创建，正在上传封面…');
        onProgress('卡片已创建，正在上传封面…');
        await _uploadCover(
          cardId,
          cover,
          onProgress: (pct) {
            final text = '正在上传封面… $pct%';
            if (mounted) setState(() => _status = text);
            onProgress(text);
          },
        );
      }
      await _refreshWithinOperation();
    } catch (e) {
      final message = '创建失败：${_errorText(e)}';
      error = message;
      if (mounted) setState(() => _status = message);
    } finally {
      _finishOperation();
    }
    return error;
  }

  Future<void> _editCardCover(WalletCard card) async {
    if (_notReadyMessage() != null || _busy) return;
    final cardName = card.name.isEmpty ? 'CARD' : card.name;
    final snapshot = widget.controller.snapshot;
    final result = await showDialog<_CoverEditResult>(
      context: context,
      barrierDismissible: false,
      builder: (_) => _CoverEditorDialog(
        mode: _CoverEditMode.target,
        title: '「$cardName」的封面',
        subtitle: '导入图片并上传后，会覆盖设备上这张卡的封面',
        initial: _CoverDraft(),
        connected: snapshot.connected && snapshot.walletSupported,
        onUpload: (payload, onProgress) =>
            _uploadCoverFromDialog(card.id, payload, onProgress),
      ),
    );
    if (result != null && mounted) {
      result.preview?.dispose();
      _toast('封面已上传到「$cardName」');
      if (!_busy) await _refresh();
    }
  }

  Future<String?> _uploadCoverFromDialog(
    int cardId,
    Uint8List payload,
    void Function(int pct) onProgress,
  ) async {
    if (!_beginOperation('正在上传封面… 0%')) {
      return _notReadyMessage() ?? '正在执行其他操作，请稍候';
    }
    String? error;
    try {
      await _uploadCover(
        cardId,
        payload,
        onProgress: (pct) {
          final text = '正在上传封面… $pct%';
          if (mounted) setState(() => _status = text);
          onProgress(pct);
        },
      );
      if (mounted) setState(() => _status = '封面已上传');
    } catch (e) {
      final message = '封面上传失败：${_errorText(e)}';
      error = message;
      if (mounted) setState(() => _status = message);
    } finally {
      _finishOperation();
    }
    return error;
  }

  /// 0x67 COVER_BEGIN → 0x68 COVER_DATA 分片 → 0x69 COVER_COMMIT。
  Future<void> _uploadCover(
    int cardId,
    Uint8List payload, {
    void Function(int pct)? onProgress,
  }) async {
    final begin = buildCoverBeginPayload(cardId, crc32(payload));
    var rsp = await widget.controller.bleRequest(
      walletChCoverBegin,
      payload: begin,
      timeoutMs: 10000,
    );
    if (rsp.isEmpty || rsp[0] != 0) {
      throw WalletException(
        '封面开始失败：${walletStatusText(rsp.isEmpty ? 0xFF : rsp[0])}',
      );
    }
    for (var off = 0; off < payload.length; off += walletChunkSize) {
      final end = math.min(off + walletChunkSize, payload.length);
      final dataRsp = await widget.controller.bleRequest(
        walletChCoverData,
        payload: buildDataFrame(off, Uint8List.sublistView(payload, off, end)),
        timeoutMs: 10000,
      );
      if (dataRsp.isEmpty || dataRsp[0] != 0) {
        throw WalletException(
          '封面上传失败：${walletStatusText(dataRsp.isEmpty ? 0xFF : dataRsp[0])}',
        );
      }
      onProgress?.call(
        math.min(100, (end * 100 / payload.length).round()),
      );
    }
    rsp = await widget.controller.bleRequest(
      walletChCoverCommit,
      payload: Uint8List(0),
      timeoutMs: 10000,
    );
    if (rsp.isEmpty || rsp[0] != 0) {
      throw WalletException(
        '封面提交失败：${walletStatusText(rsp.isEmpty ? 0xFF : rsp[0])}',
      );
    }
  }

  Widget _rowButton(
    BuildContext context,
    String label,
    VoidCallback? onPressed, {
    Color? background,
  }) {
    return OutlinedButton(
      onPressed: onPressed,
      style: OutlinedButton.styleFrom(
        backgroundColor: background,
        minimumSize: const Size(0, 34),
        padding: const EdgeInsets.symmetric(horizontal: 10, vertical: 6),
        visualDensity: VisualDensity.compact,
        textStyle: Theme.of(context).textTheme.labelMedium,
      ),
      child: Text(label),
    );
  }

  Widget _buildCardRow(
    BuildContext context,
    WalletCard card,
    bool current,
    bool canOperate,
  ) {
    final theme = Theme.of(context);
    final ark = theme.brightness == Brightness.dark;
    final name = card.name.isEmpty ? 'CARD' : card.name;
    final meta =
        '${walletKindName(card.kind)} · ${walletUidText(card.uid, card.uidLen)}';
    final actions = Wrap(
      spacing: 6,
      runSpacing: 6,
      children: [
        _rowButton(
          context,
          '选中',
          canOperate ? () => _selectCard(card) : null,
          background: current ? theme.colorScheme.primaryContainer : null,
        ),
        _rowButton(
          context,
          '改名',
          canOperate ? () => _renameCard(card) : null,
        ),
        _rowButton(
          context,
          '删除',
          canOperate ? () => _deleteCard(card) : null,
        ),
        _rowButton(
          context,
          '封面',
          canOperate ? () => _editCardCover(card) : null,
        ),
      ],
    );
    final body = Column(
      crossAxisAlignment: CrossAxisAlignment.start,
      children: [
        Row(
          children: [
            Flexible(
              child: Text(
                name,
                style: theme.textTheme.titleSmall,
                overflow: TextOverflow.ellipsis,
              ),
            ),
            if (current) ...[
              const SizedBox(width: 6),
              Container(
                padding: const EdgeInsets.symmetric(horizontal: 6, vertical: 2),
                decoration: BoxDecoration(
                  color: theme.colorScheme.primary,
                  borderRadius: BorderRadius.circular(ark ? 0 : 4),
                ),
                child: Text(
                  '当前',
                  style: theme.textTheme.labelSmall?.copyWith(
                    color: theme.colorScheme.onPrimary,
                  ),
                ),
              ),
            ],
          ],
        ),
        const SizedBox(height: 2),
        Text(
          meta,
          style: theme.textTheme.bodySmall,
          overflow: TextOverflow.ellipsis,
        ),
      ],
    );
    return Container(
      padding: const EdgeInsets.symmetric(horizontal: 10, vertical: 8),
      decoration: BoxDecoration(
        color: theme.colorScheme.surfaceContainer,
        border: Border.all(
          color: current
              ? theme.colorScheme.primary
              : theme.colorScheme.outline,
          width: current ? 2 : 1,
        ),
        borderRadius: BorderRadius.circular(ark ? 0 : 10),
      ),
      child: LayoutBuilder(
        builder: (context, constraints) {
          if (constraints.maxWidth >= 520) {
            return Row(
              children: [
                Expanded(child: body),
                const SizedBox(width: 10),
                actions,
              ],
            );
          }
          return Column(
            crossAxisAlignment: CrossAxisAlignment.start,
            children: [body, const SizedBox(height: 6), actions],
          );
        },
      ),
    );
  }

  @override
  Widget build(BuildContext context) {
    final theme = Theme.of(context);
    final notReady = _notReadyMessage();
    final canOperate = notReady == null && !_busy;
    final statusText = notReady ?? _status;
    return WorkbenchPanel(
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          Row(
            children: [
              Icon(
                Icons.contactless_outlined,
                size: 22,
                color: theme.colorScheme.primary,
              ),
              const SizedBox(width: 8),
              Text('NFC 卡包', style: theme.textTheme.titleLarge),
              const Spacer(),
              IconButton(
                tooltip: '刷新卡包',
                onPressed: canOperate ? _refresh : null,
                icon: const Icon(Icons.refresh),
              ),
            ],
          ),
          const SizedBox(height: 4),
          Text(statusText, style: theme.textTheme.bodySmall),
          if (_busy) ...[
            const SizedBox(height: 8),
            const LinearProgressIndicator(minHeight: 2),
          ],
          const SizedBox(height: 12),
          FilledButton.icon(
            onPressed: canOperate ? _openCreateDialog : null,
            icon: const Icon(Icons.add_card_outlined),
            label: const Text('创建新卡'),
          ),
          const SizedBox(height: 12),
          if (_cards.isEmpty)
            Text(
              '卡包为空。先创建一张 NTAG 卡，或在设备上读卡复制。',
              style: theme.textTheme.bodySmall,
            )
          else
            Column(
              children: [
                for (var i = 0; i < _cards.length; i++) ...[
                  if (i > 0) const SizedBox(height: 6),
                  _buildCardRow(
                    context,
                    _cards[i],
                    i == _currentIndex,
                    canOperate,
                  ),
                ],
              ],
            ),
        ],
      ),
    );
  }
}

// ---------------------------------------------------------------------------
// 新建卡片弹窗
// ---------------------------------------------------------------------------

class _CreateCardRequest {
  const _CreateCardRequest({
    required this.kind,
    required this.uid,
    required this.name,
    required this.content,
    required this.coverPayload,
  });

  final int kind;
  final Uint8List uid;
  final String name;
  final Uint8List content;
  final Uint8List? coverPayload;
}

typedef _CreateCardHandler =
    Future<String?> Function(
      _CreateCardRequest request,
      void Function(String status) onProgress,
    );

class _CreateCardDialog extends StatefulWidget {
  const _CreateCardDialog({super.key, required this.onCreate});

  final _CreateCardHandler onCreate;

  @override
  State<_CreateCardDialog> createState() => _CreateCardDialogState();
}

class _CreateCardDialogState extends State<_CreateCardDialog> {
  final _uidController = TextEditingController();
  final _nameController = TextEditingController();
  final _ndefController = TextEditingController();
  final _draft = _CoverDraft();

  int _kind = walletKindNtag215;
  bool _submitting = false;
  String _progress = '';
  String _error = '';

  @override
  void dispose() {
    _uidController.dispose();
    _nameController.dispose();
    _ndefController.dispose();
    _draft.dispose();
    super.dispose();
  }

  Future<void> _openCoverEditor() async {
    if (_submitting) return;
    final result = await showDialog<_CoverEditResult>(
      context: context,
      barrierDismissible: false,
      builder: (_) => _CoverEditorDialog(
        mode: _CoverEditMode.create,
        title: '新卡封面',
        subtitle: '440×200 · 1-bit · 创建卡片时一起上传',
        initial: _draft,
        connected: true,
      ),
    );
    if (result == null || !mounted) {
      result?.preview?.dispose();
      return;
    }
    setState(() => _draft.apply(result));
  }

  void _removeCover() {
    if (_submitting) return;
    setState(_draft.clear);
  }

  Future<void> _submit() async {
    if (_submitting) return;
    Uint8List uid;
    try {
      final uidField = _uidController.text.trim();
      uid = uidField.isEmpty
          ? walletRandomUid()
          : walletHexToUid(uidField, 7);
    } on FormatException catch (e) {
      setState(() => _error = '${e.message}');
      return;
    }
    final content = Uint8List.fromList(utf8.encode(_ndefController.text));
    if (content.isEmpty) {
      setState(() => _error = 'NDEF 文本不能为空');
      return;
    }
    if (content.length > 500) {
      setState(() => _error = 'NDEF 文本最多 500 字节');
      return;
    }
    final rawName = _nameController.text.trim();
    final name = rawName.isEmpty ? walletKindName(_kind) : rawName;
    final nameBytes = Uint8List.fromList(utf8.encode(name));
    if (nameBytes.length > 23) {
      setState(() => _error = '名称最多 23 字节');
      return;
    }
    setState(() {
      _submitting = true;
      _error = '';
      _progress = '';
    });
    String? error;
    try {
      error = await widget.onCreate(
        _CreateCardRequest(
          kind: _kind,
          uid: uid,
          name: name,
          content: content,
          coverPayload: _draft.payload,
        ),
        (status) {
          if (mounted) setState(() => _progress = status);
        },
      );
    } catch (e) {
      error = '创建失败：$e';
    }
    if (!mounted) return;
    final message = error;
    if (message != null) {
      final text = message;
      setState(() {
        _submitting = false;
        _error = text;
        _progress = '';
      });
    } else {
      Navigator.of(context).pop(true);
    }
  }

  @override
  Widget build(BuildContext context) {
    final theme = Theme.of(context);
    final hasCover = _draft.payload != null;
    return PopScope(
      canPop: !_submitting,
      child: AlertDialog(
        title: const Text('创建新卡'),
      content: SizedBox(
        width: 460,
        child: SingleChildScrollView(
          child: Column(
            mainAxisSize: MainAxisSize.min,
            crossAxisAlignment: CrossAxisAlignment.start,
            children: [
              Row(
                crossAxisAlignment: CrossAxisAlignment.start,
                children: [
                  Expanded(
                    flex: 2,
                    child: DropdownButtonFormField<int>(
                      key: const ValueKey('wallet-kind'),
                      initialValue: _kind,
                      decoration: const InputDecoration(labelText: '类型'),
                      isExpanded: true,
                      items: [
                        for (final kind in walletNtagKinds)
                          DropdownMenuItem(
                            value: kind,
                            child: Text(walletKindName(kind)),
                          ),
                      ],
                      onChanged: _submitting
                          ? null
                          : (value) {
                              if (value != null) {
                                setState(() => _kind = value);
                              }
                            },
                    ),
                  ),
                  const SizedBox(width: 10),
                  Expanded(
                    flex: 3,
                    child: TextField(
                      controller: _uidController,
                      enabled: !_submitting,
                      maxLength: 14,
                      decoration: const InputDecoration(
                        labelText: 'UID（14 位十六进制）',
                        hintText: '04A01122334455',
                        counterText: '',
                      ),
                    ),
                  ),
                ],
              ),
              const SizedBox(height: 12),
              TextField(
                controller: _nameController,
                enabled: !_submitting,
                maxLength: 23,
                decoration: const InputDecoration(
                  labelText: '卡片名称',
                  hintText: '我的 NTAG 卡',
                  counterText: '',
                ),
              ),
              const SizedBox(height: 12),
              TextField(
                controller: _ndefController,
                enabled: !_submitting,
                maxLines: 2,
                maxLength: 500,
                decoration: const InputDecoration(
                  labelText: 'NDEF 文本',
                  hintText: 'Hello FrameFilm',
                  counterText: '',
                ),
              ),
              const SizedBox(height: 12),
              Text('封面（可选）', style: theme.textTheme.labelMedium),
              const SizedBox(height: 8),
              Row(
                crossAxisAlignment: CrossAxisAlignment.start,
                children: [
                  if (_draft.preview != null) ...[
                    SizedBox(
                      width: 132,
                      child: AspectRatio(
                        aspectRatio: walletCoverWidth / walletCoverHeight,
                        child: Container(
                          decoration: BoxDecoration(
                            color: Colors.white,
                            border: Border.all(
                              color: theme.colorScheme.outline,
                              width: 2,
                            ),
                          ),
                          clipBehavior: Clip.antiAlias,
                          child: RawImage(
                            image: _draft.preview,
                            fit: BoxFit.fill,
                            filterQuality: FilterQuality.none,
                          ),
                        ),
                      ),
                    ),
                    const SizedBox(width: 12),
                  ],
                  Expanded(
                    child: Wrap(
                      spacing: 8,
                      runSpacing: 8,
                      children: [
                        OutlinedButton(
                          onPressed: _submitting ? null : _openCoverEditor,
                          child: Text(hasCover ? '编辑封面' : '添加封面'),
                        ),
                        if (hasCover)
                          OutlinedButton(
                            onPressed: _submitting ? null : _removeCover,
                            child: const Text('移除封面'),
                          ),
                      ],
                    ),
                  ),
                ],
              ),
              const SizedBox(height: 6),
              Text(
                hasCover
                    ? '封面已就绪，创建卡片时一起上传。'
                    : '440×200 1-bit · 封面可选，不选也能创建。',
                style: theme.textTheme.bodySmall,
              ),
              if (_error.isNotEmpty) ...[
                const SizedBox(height: 8),
                Text(
                  _error,
                  style: theme.textTheme.bodySmall?.copyWith(
                    color: theme.colorScheme.error,
                  ),
                ),
              ],
              if (_progress.isNotEmpty) ...[
                const SizedBox(height: 8),
                Text(_progress, style: theme.textTheme.bodySmall),
                const SizedBox(height: 4),
                const LinearProgressIndicator(minHeight: 2),
              ],
            ],
          ),
        ),
      ),
        actions: [
          OutlinedButton(
            onPressed: _submitting ? null : () => Navigator.of(context).pop(),
            child: const Text('取消'),
          ),
          FilledButton(
            onPressed: _submitting ? null : _submit,
            child: const Text('创建 NTAG 卡'),
          ),
        ],
      ),
    );
  }
}

// ---------------------------------------------------------------------------
// 封面编辑器（新建卡与已有卡共用）
// ---------------------------------------------------------------------------

enum _CoverEditMode { create, target }

class _CoverDraft {
  Uint8List? imageBytes;
  int rot = 0;
  double scale = 1;
  double offX = 0;
  double offY = 0;
  int threshold = 128;
  bool dither = false;
  bool fitCover = true;
  Uint8List? payload;
  ui.Image? preview;

  void apply(_CoverEditResult result) {
    preview?.dispose();
    imageBytes = result.imageBytes;
    rot = result.rot;
    scale = result.scale;
    offX = result.offX;
    offY = result.offY;
    threshold = result.threshold;
    dither = result.dither;
    fitCover = result.fitCover;
    payload = result.payload;
    preview = result.preview;
  }

  /// 与 ForFilm coverClear 一致：清图并复位构图，保留阈值 / 抖动。
  void clear() {
    preview?.dispose();
    preview = null;
    imageBytes = null;
    payload = null;
    rot = 0;
    scale = 1;
    offX = 0;
    offY = 0;
    fitCover = true;
  }

  void dispose() {
    preview?.dispose();
    preview = null;
  }
}

class _CoverEditResult {
  const _CoverEditResult({
    required this.imageBytes,
    required this.rot,
    required this.scale,
    required this.offX,
    required this.offY,
    required this.threshold,
    required this.dither,
    required this.fitCover,
    required this.payload,
    required this.preview,
  });

  final Uint8List? imageBytes;
  final int rot;
  final double scale;
  final double offX;
  final double offY;
  final int threshold;
  final bool dither;
  final bool fitCover;
  final Uint8List? payload;
  final ui.Image? preview;
}

typedef _CoverUploadHandler =
    Future<String?> Function(
      Uint8List payload,
      void Function(int pct) onProgress,
    );

class _CoverEditorDialog extends StatefulWidget {
  const _CoverEditorDialog({
    super.key,
    required this.mode,
    required this.title,
    required this.subtitle,
    required this.initial,
    required this.connected,
    this.onUpload,
  });

  final _CoverEditMode mode;
  final String title;
  final String subtitle;
  final _CoverDraft initial;
  final bool connected;
  final _CoverUploadHandler? onUpload;

  @override
  State<_CoverEditorDialog> createState() => _CoverEditorDialogState();
}

class _CoverEditorDialogState extends State<_CoverEditorDialog> {
  static const double _scaleMin = 0.2;
  static const double _scaleMax = 8;

  ui.Image? _source;
  Uint8List? _imageBytes;
  int _rot = 0;
  double _scale = 1;
  double _offX = 0;
  double _offY = 0;
  int _threshold = 128;
  bool _dither = false;
  bool _fitCover = true;
  Uint8List? _payload;
  ui.Image? _preview;

  final List<ui.Image> _retired = [];
  bool _rendering = false;
  bool _renderPending = false;
  int _renderEpoch = 0;
  bool _previewTransferred = false;

  bool _importingImage = false;
  bool _uploading = false;
  bool _closing = false;
  String? _message;
  String? _error;
  String? _progressText;

  int _lastPointerCount = 0;
  double _gestureStartScale = 1;

  @override
  void initState() {
    super.initState();
    final initial = widget.initial;
    _imageBytes = initial.imageBytes;
    _rot = initial.rot;
    _scale = initial.scale;
    _offX = initial.offX;
    _offY = initial.offY;
    _threshold = initial.threshold;
    _dither = initial.dither;
    _fitCover = initial.fitCover;
    final bytes = _imageBytes;
    if (bytes != null) {
      unawaited(_restoreInitialImage(bytes));
    }
  }

  @override
  void dispose() {
    _renderEpoch++;
    if (_rendering) {
      final source = _source;
      if (source != null) _retired.add(source);
      _source = null;
    } else {
      _source?.dispose();
      _source = null;
      for (final image in _retired) {
        image.dispose();
      }
      _retired.clear();
    }
    if (!_previewTransferred) _preview?.dispose();
    _preview = null;
    super.dispose();
  }

  double _clampScale(double value) {
    if (!value.isFinite) return 1;
    return value.clamp(_scaleMin, _scaleMax).toDouble();
  }

  void _disposeRetiredIfIdle() {
    if (_rendering || _retired.isEmpty) return;
    for (final image in _retired) {
      image.dispose();
    }
    _retired.clear();
  }

  void _replaceSource(ui.Image? next) {
    final old = _source;
    _source = next;
    if (old != null) _retired.add(old);
    _renderEpoch++;
    _disposeRetiredIfIdle();
  }

  Future<void> _restoreInitialImage(Uint8List bytes) async {
    try {
      final image = await decodeCompositionSource(bytes);
      if (!mounted) {
        image.dispose();
        return;
      }
      _replaceSource(image);
      await _render();
    } catch (_) {
      if (mounted) {
        setState(() {
          _imageBytes = null;
          _error = '封面图片读取失败';
        });
      }
    }
  }

  Future<void> _pickImage() async {
    if (_uploading || _importingImage) return;
    setState(() {
      _importingImage = true;
      _error = null;
    });
    try {
      final photos = await pickFramePhotos(multiple: false);
      if (photos.isEmpty || !mounted) return;
      final bytes = photos.first.bytes;
      final image = await decodeCompositionSource(bytes);
      if (!mounted) {
        image.dispose();
        return;
      }
      _imageBytes = bytes;
      _rot = 0;
      _scale = 1;
      _offX = 0;
      _offY = 0;
      _fitCover = true;
      _replaceSource(image);
      setState(() {
        _message = '封面已导入：已铺满画布，可拖动 / 缩放调整构图';
      });
      await _render();
    } catch (_) {
      if (mounted) setState(() => _error = '封面图片读取失败');
    } finally {
      if (mounted) setState(() => _importingImage = false);
    }
  }

  Future<void> _render() async {
    if (_source == null) {
      if (!mounted) return;
      setState(() {
        _payload = null;
        _preview?.dispose();
        _preview = null;
      });
      return;
    }
    if (_rendering) {
      _renderPending = true;
      return;
    }
    _rendering = true;
    final epoch = _renderEpoch;
    try {
      while (true) {
        _renderPending = false;
        final source = _source;
        if (source == null || epoch != _renderEpoch) break;
        final result = await _renderCoverImage(
          source: source,
          rot: _rot,
          scale: _scale,
          offX: _offX,
          offY: _offY,
          threshold: _threshold,
          dither: _dither,
          fitCover: _fitCover,
        );
        if (!mounted || epoch != _renderEpoch) {
          result.preview.dispose();
          break;
        }
        setState(() {
          _payload = result.payload;
          _preview?.dispose();
          _preview = result.preview;
          _error = null;
        });
        if (!_renderPending) break;
      }
    } catch (_) {
      if (mounted && epoch == _renderEpoch) {
        setState(() => _error = '封面预览生成失败');
      }
    } finally {
      _rendering = false;
      _disposeRetiredIfIdle();
      if (_renderPending && mounted) {
        _renderPending = false;
        unawaited(_render());
      }
    }
  }

  void _rotate() {
    if (_source == null || _uploading) return;
    setState(() => _rot = (_rot + 1) % 4);
    unawaited(_render());
  }

  void _toggleFitMode() {
    if (_source == null || _uploading) return;
    setState(() {
      _fitCover = !_fitCover;
      _scale = 1;
      _offX = 0;
      _offY = 0;
    });
    unawaited(_render());
  }

  void _resetTransform() {
    if (_source == null || _uploading) return;
    setState(() {
      _rot = 0;
      _scale = 1;
      _offX = 0;
      _offY = 0;
      _fitCover = true;
    });
    unawaited(_render());
  }

  void _clear() {
    if (_uploading) return;
    _replaceSource(null);
    _imageBytes = null;
    _rot = 0;
    _scale = 1;
    _offX = 0;
    _offY = 0;
    _fitCover = true;
    setState(() {
      _payload = null;
      _preview?.dispose();
      _preview = null;
      _message = null;
      _error = null;
    });
  }

  void _setScale(double value) {
    if (_source == null || _uploading) return;
    final next = _clampScale(value);
    if ((next - _scale).abs() < 0.0001) return;
    setState(() => _scale = next);
    unawaited(_render());
  }

  void _setThreshold(int value) {
    if (_source == null || _uploading) return;
    final next = value < 1 ? 1 : (value > 254 ? 254 : value);
    if (next == _threshold) return;
    setState(() => _threshold = next);
    unawaited(_render());
  }

  void _setDither(bool value) {
    if (_source == null || _uploading) return;
    if (value == _dither) return;
    setState(() => _dither = value);
    unawaited(_render());
  }

  void _onScaleStart(ScaleStartDetails details) {
    if (_source == null || _uploading) return;
    _lastPointerCount = 0;
    _gestureStartScale = _scale;
  }

  void _onScaleUpdate(
    ScaleUpdateDetails details,
    double viewWidth,
    double viewHeight,
  ) {
    if (_source == null || _uploading) return;
    if (details.pointerCount >= 2) {
      if (_lastPointerCount < 2) {
        _gestureStartScale = _scale;
      }
      _lastPointerCount = details.pointerCount;
      final next = _clampScale(_gestureStartScale * details.scale);
      if ((next - _scale).abs() > 0.001) {
        setState(() => _scale = next);
        unawaited(_render());
      }
      return;
    }
    _lastPointerCount = details.pointerCount;
    if (viewWidth <= 0 || viewHeight <= 0) return;
    final dx = details.focalPointDelta.dx * walletCoverWidth / viewWidth;
    final dy = details.focalPointDelta.dy * walletCoverHeight / viewHeight;
    if (dx == 0 && dy == 0) return;
    setState(() {
      _offX += dx;
      _offY += dy;
    });
    unawaited(_render());
  }

  void _onPointerSignal(PointerSignalEvent event) {
    if (event is! PointerScrollEvent) return;
    if (_source == null || _uploading) return;
    final factor = event.scrollDelta.dy > 0 ? 0.9 : 1.1;
    final next = _clampScale(_scale * factor);
    if ((next - _scale).abs() < 0.0001) return;
    setState(() => _scale = next);
    unawaited(_render());
  }

  void _close() {
    if (_uploading || _closing) return;
    _closing = true;
    Navigator.of(context).pop();
  }

  void _popWithResult({required bool keepPreview}) {
    if (_closing) return;
    _closing = true;
    if (keepPreview) _previewTransferred = true;
    final result = _CoverEditResult(
      imageBytes: _imageBytes,
      rot: _rot,
      scale: _scale,
      offX: _offX,
      offY: _offY,
      threshold: _threshold,
      dither: _dither,
      fitCover: _fitCover,
      payload: _payload,
      preview: keepPreview ? _preview : null,
    );
    Navigator.of(context).pop(result);
  }

  Future<void> _confirm() async {
    if (_closing) return;
    final payload = _payload;
    if (payload == null) {
      setState(() => _error = '请先导入封面图片');
      return;
    }
    if (_uploading || _importingImage) return;
    if (widget.mode == _CoverEditMode.target) {
      final upload = widget.onUpload;
      if (upload == null || !widget.connected) {
        setState(() => _error = '设备未连接，无法上传封面');
        return;
      }
      setState(() {
        _uploading = true;
        _error = null;
        _progressText = '正在上传封面… 0%';
      });
      String? error;
      try {
        error = await upload(payload, (pct) {
          if (mounted) setState(() => _progressText = '正在上传封面… $pct%');
        });
      } catch (e) {
        error = '封面上传失败：$e';
      }
      if (!mounted) return;
      if (error != null) {
        setState(() {
          _uploading = false;
          _error = error;
          _progressText = null;
        });
      } else {
        _popWithResult(keepPreview: false);
      }
      return;
    }
    _popWithResult(keepPreview: true);
  }

  Widget _previewArea(BuildContext context) {
    final theme = Theme.of(context);
    final ark = theme.brightness == Brightness.dark;
    return AspectRatio(
      aspectRatio: walletCoverWidth / walletCoverHeight,
      child: LayoutBuilder(
        builder: (context, constraints) {
          final viewWidth = constraints.maxWidth;
          final viewHeight = constraints.maxHeight;
          return Listener(
            onPointerSignal: _onPointerSignal,
            child: RawGestureDetector(
              behavior: HitTestBehavior.opaque,
              gestures: <Type, GestureRecognizerFactory>{
                _EagerScaleGestureRecognizer:
                    GestureRecognizerFactoryWithHandlers<
                      _EagerScaleGestureRecognizer
                    >(
                      () => _EagerScaleGestureRecognizer(),
                      (instance) {
                        instance.onStart = _onScaleStart;
                        instance.onUpdate = (details) =>
                            _onScaleUpdate(details, viewWidth, viewHeight);
                        instance.onEnd = (_) => _lastPointerCount = 0;
                      },
                    ),
              },
              child: Container(
                decoration: BoxDecoration(
                  color: Colors.white,
                  border: Border.all(
                    color: theme.colorScheme.outline,
                    width: 2,
                  ),
                  borderRadius: BorderRadius.circular(ark ? 0 : 10),
                ),
                clipBehavior: Clip.antiAlias,
                child: Stack(
                  fit: StackFit.expand,
                  children: [
                    if (_preview != null)
                      RawImage(
                        image: _preview,
                        fit: BoxFit.fill,
                        filterQuality: FilterQuality.none,
                      )
                    else
                      Center(
                        child: Padding(
                          padding: const EdgeInsets.all(12),
                          child: Text(
                            '导入图片后可在这里预览 1-bit 效果',
                            textAlign: TextAlign.center,
                            style: theme.textTheme.bodySmall,
                          ),
                        ),
                      ),
                    if (_rendering && _preview == null)
                      const Center(child: CircularProgressIndicator()),
                    if (_rendering && _preview != null)
                      const Align(
                        alignment: Alignment.bottomCenter,
                        child: LinearProgressIndicator(minHeight: 2),
                      ),
                  ],
                ),
              ),
            ),
          );
        },
      ),
    );
  }

  @override
  Widget build(BuildContext context) {
    final theme = Theme.of(context);
    final hasImage = _source != null;
    final busy = _uploading || _importingImage;
    final controlsEnabled = hasImage && !busy;
    final hasPayload = _payload != null;
    final confirmEnabled =
        hasPayload &&
        !busy &&
        !_rendering &&
        (widget.mode != _CoverEditMode.target || widget.connected);
    final confirmLabel = widget.mode == _CoverEditMode.target ? '上传封面' : '完成';
    final hint = hasImage
        ? '导入后默认铺满画布；可拖动 / 缩放微调，或切到「完整显示」看整张图'
        : '导入图片后可预览 1-bit 效果，默认铺满画布';
    return PopScope(
      canPop: !_uploading,
      child: AlertDialog(
        titlePadding: const EdgeInsets.fromLTRB(24, 20, 12, 0),
      title: Row(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          Expanded(
            child: Column(
              crossAxisAlignment: CrossAxisAlignment.start,
              mainAxisSize: MainAxisSize.min,
              children: [
                Text(widget.title),
                const SizedBox(height: 2),
                Text(widget.subtitle, style: theme.textTheme.bodySmall),
              ],
            ),
          ),
          IconButton(
            tooltip: '关闭',
            onPressed: _uploading ? null : _close,
            icon: const Icon(Icons.close),
          ),
        ],
      ),
      content: SizedBox(
        width: 520,
        child: SingleChildScrollView(
          child: Column(
            mainAxisSize: MainAxisSize.min,
            crossAxisAlignment: CrossAxisAlignment.start,
            children: [
              _previewArea(context),
              const SizedBox(height: 12),
              Wrap(
                spacing: 8,
                runSpacing: 8,
                children: [
                  OutlinedButton(
                    onPressed: busy ? null : _pickImage,
                    child: Text(_importingImage ? '正在导入…' : '导入图片'),
                  ),
                  OutlinedButton(
                    onPressed: controlsEnabled ? _rotate : null,
                    child: const Text('旋转 90°'),
                  ),
                  Tooltip(
                    message: _fitCover
                        ? '当前铺满画幅：超出部分会被裁掉，点击改为完整显示'
                        : '当前完整显示：整张图都能看到，点击改为铺满裁切',
                    child: OutlinedButton(
                      onPressed: controlsEnabled ? _toggleFitMode : null,
                      child: Text(_fitCover ? '铺满裁切' : '完整显示'),
                    ),
                  ),
                  OutlinedButton(
                    onPressed: controlsEnabled ? _resetTransform : null,
                    child: const Text('重置'),
                  ),
                  OutlinedButton(
                    onPressed: controlsEnabled ? _clear : null,
                    child: const Text('清除'),
                  ),
                ],
              ),
              const SizedBox(height: 10),
              Row(
                children: [
                  Text(
                    '缩放 ${(_scale * 100).round()}%',
                    style: theme.textTheme.labelMedium,
                  ),
                  const SizedBox(width: 8),
                  Expanded(
                    child: Slider(
                      value: (_scale * 100).clamp(20.0, 800.0).toDouble(),
                      min: 20,
                      max: 800,
                      divisions: 156,
                      onChanged: controlsEnabled
                          ? (value) => _setScale(value / 100)
                          : null,
                    ),
                  ),
                ],
              ),
              Row(
                children: [
                  Text(
                    '阈值 $_threshold',
                    style: theme.textTheme.labelMedium,
                  ),
                  const SizedBox(width: 8),
                  Expanded(
                    child: Slider(
                      value: _threshold.clamp(1, 254).toDouble(),
                      min: 1,
                      max: 254,
                      divisions: 253,
                      onChanged: controlsEnabled
                          ? (value) => _setThreshold(value.round())
                          : null,
                    ),
                  ),
                ],
              ),
              Row(
                children: [
                  Checkbox(
                    value: _dither,
                    onChanged: controlsEnabled
                        ? (value) => _setDither(value ?? false)
                        : null,
                  ),
                  const Text('抖动'),
                ],
              ),
              const SizedBox(height: 4),
              Text(hint, style: theme.textTheme.bodySmall),
              if (_message != null) ...[
                const SizedBox(height: 6),
                Text(
                  _message!,
                  style: theme.textTheme.bodySmall?.copyWith(
                    color: theme.colorScheme.secondary,
                  ),
                ),
              ],
              if (_error != null) ...[
                const SizedBox(height: 6),
                Text(
                  _error!,
                  style: theme.textTheme.bodySmall?.copyWith(
                    color: theme.colorScheme.error,
                  ),
                ),
              ],
              if (_progressText != null) ...[
                const SizedBox(height: 6),
                Text(_progressText!, style: theme.textTheme.bodySmall),
                const SizedBox(height: 4),
                const LinearProgressIndicator(minHeight: 2),
              ],
            ],
          ),
        ),
      ),
        actions: [
          OutlinedButton(
            onPressed: _uploading ? null : _close,
            child: const Text('取消'),
          ),
          FilledButton(
            onPressed: confirmEnabled ? _confirm : null,
            child: Text(confirmLabel),
          ),
        ],
      ),
    );
  }
}

/// 把源图按「铺满裁切 / 完整显示 + 缩放 / 位移 / 旋转」画到 440×200，
/// 再量化成 1bpp。与 nfc-wallet.js coverRender 的几何与位序一致。
Future<({Uint8List payload, ui.Image preview})> _renderCoverImage({
  required ui.Image source,
  required int rot,
  required double scale,
  required double offX,
  required double offY,
  required int threshold,
  required bool dither,
  required bool fitCover,
}) async {
  final turns = ((rot % 4) + 4) % 4;
  final rw = turns.isEven ? source.width : source.height;
  final rh = turns.isEven ? source.height : source.width;
  final fit = fitCover
      ? math.max(walletCoverWidth / rw, walletCoverHeight / rh)
      : math.min(walletCoverWidth / rw, walletCoverHeight / rh);
  final s = fit * scale;
  final recorder = ui.PictureRecorder();
  final canvas = ui.Canvas(recorder);
  canvas.drawColor(const ui.Color(0xFFFFFFFF), ui.BlendMode.src);
  canvas.translate(walletCoverWidth / 2 + offX, walletCoverHeight / 2 + offY);
  canvas.rotate(turns * math.pi / 2);
  final sw = source.width.toDouble();
  final sh = source.height.toDouble();
  canvas.drawImageRect(
    source,
    ui.Rect.fromLTWH(0, 0, sw, sh),
    ui.Rect.fromLTWH(-sw * s / 2, -sh * s / 2, sw * s, sh * s),
    ui.Paint()
      ..filterQuality = ui.FilterQuality.high
      ..isAntiAlias = true,
  );
  final picture = recorder.endRecording();
  try {
    final composed = await picture.toImage(
      walletCoverWidth,
      walletCoverHeight,
    );
    try {
      final data = await composed.toByteData(
        format: ui.ImageByteFormat.rawRgba,
      );
      if (data == null) throw StateError('封面预览生成失败');
      final rgba = data.buffer.asUint8List(
        data.offsetInBytes,
        data.lengthInBytes,
      );
      final quantized = quantizeCoverRgba(
        rgba,
        threshold: threshold,
        dither: dither,
      );
      final preview = await imageFromRgba(
        quantized.previewRgba,
        walletCoverWidth,
        walletCoverHeight,
      );
      return (payload: quantized.payload, preview: preview);
    } finally {
      composed.dispose();
    }
  } finally {
    picture.dispose();
  }
}

/// 让封面预览优先抢到拖动 / 双指缩放手势，避免被外层滚动视图抢走。
class _EagerScaleGestureRecognizer extends ScaleGestureRecognizer {
  @override
  void addAllowedPointer(PointerDownEvent event) {
    super.addAllowedPointer(event);
    resolve(GestureDisposition.accepted);
  }
}
