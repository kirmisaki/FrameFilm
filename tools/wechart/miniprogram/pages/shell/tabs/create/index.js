const store = require('../../../../platform/store');

Component({
  options: {
    styleIsolation: 'apply-shared'
  },
  data: {
    connected: false
  },

  lifetimes: {
    attached: function () {
      this._unsub = store.subscribe(function (state) {
        this.setData({ connected: state.connected });
      }.bind(this));
      this.setData({ connected: store.get().connected });
    },
    detached: function () {
      if (this._unsub) this._unsub();
    }
  },

  methods: {
    /* 先进入功能页，由功能页自己决定何时选图/拍照 */
    onAlbum: function () {
      wx.navigateTo({ url: '/pages/frame/index?tool=album' });
    },

    onCamera: function () {
      wx.navigateTo({ url: '/pages/frame/index?tool=camera' });
    },

    onBatch: function () {
      wx.navigateTo({ url: '/pages/batch/index' });
    },

    onQuote: function () {
      wx.navigateTo({ url: '/pages/quote/index' });
    },

    onCalendar: function () {
      wx.navigateTo({ url: '/pages/calendar/index' });
    }
  }
});
