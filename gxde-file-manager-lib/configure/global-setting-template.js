{
    "groups": [
        {
            "key": "base",
            "name": qsTranslate("GenerateSettingTranslate", "Basic"),
            "groups": [
                {
                    "key": "open_action",
                    "name": qsTranslate("GenerateSettingTranslate", "Open behavior"),
                    "options": [
                        {
                            "key": "allways_open_on_new_window",
                            "type": "checkbox",
                            "text": qsTranslate("GenerateSettingTranslate", "Always open folder in new window"),
                            "default": false
                        },
                        {
                            "key": "open_file_action",
                            "name": qsTranslate("GenerateSettingTranslate", "Open file:"),
                            "type": "combobox",
                            "items": [
                                qsTranslate("GenerateSettingTranslate", "Click"),
                                qsTranslate("GenerateSettingTranslate", "Double click")
                            ],
                            "default": 1
                        }
                    ]
                },
                {
                    "key": "new_tab_windows",
                    "name": qsTranslate("GenerateSettingTranslate", "New window and tab"),
                    "options": [
                        {
                            "key": "default_window_path",
                            "name": qsTranslate("GenerateSettingTranslate", "Open from default window:"),
                            "type": "combobox",
                            "items": {
                                "values": [
                                    qsTranslate("GenerateSettingTranslate", "Computer"),
                                    qsTranslate("GenerateSettingTranslate", "Home"),
                                    qsTranslate("GenerateSettingTranslate", "Desktop"),
                                    qsTranslate("GenerateSettingTranslate", "Videos"),
                                    qsTranslate("GenerateSettingTranslate", "Music"),
                                    qsTranslate("GenerateSettingTranslate", "Pictures"),
                                    qsTranslate("GenerateSettingTranslate", "Documents"),
                                    qsTranslate("GenerateSettingTranslate", "Downloads")
                                ],
                                "keys": [
                                    "computer:///",
                                    "standard://home",
                                    "standard://desktop",
                                    "standard://videos",
                                    "standard://music",
                                    "standard://pictures",
                                    "standard://documents",
                                    "standard://downloads"
                                ]
                            },
                            "default": "computer:///"
                        },
                        {
                            "key": "new_tab_path",
                            "name": qsTranslate("GenerateSettingTranslate", "Open in new tab:"),
                            "type": "combobox",
                            "items": {
                                "values": [
                                    qsTranslate("GenerateSettingTranslate", "Current Directory"),
                                    qsTranslate("GenerateSettingTranslate", "Computer"),
                                    qsTranslate("GenerateSettingTranslate", "Home"),
                                    qsTranslate("GenerateSettingTranslate", "Desktop"),
                                    qsTranslate("GenerateSettingTranslate", "Videos"),
                                    qsTranslate("GenerateSettingTranslate", "Music"),
                                    qsTranslate("GenerateSettingTranslate", "Pictures"),
                                    qsTranslate("GenerateSettingTranslate", "Documents"),
                                    qsTranslate("GenerateSettingTranslate", "Downloads")
                                ],
                                "keys": [
                                    "",
                                    "computer:///",
                                    "standard://home",
                                    "standard://desktop",
                                    "standard://videos",
                                    "standard://music",
                                    "standard://pictures",
                                    "standard://documents",
                                    "standard://downloads"
                                ]
                            },
                            "default": ""
                        }
                    ]
                },
                {
                    "key": "default_view",
                    "name": qsTranslate("GenerateSettingTranslate", "View"),
                    "options": [
                        {
                            "key": "icon_size",
                            "name": qsTranslate("GenerateSettingTranslate", "Default size:"),
                            "type": "combobox",
                            "items": [
                                qsTranslate("GenerateSettingTranslate", "Extra small"),
                                qsTranslate("GenerateSettingTranslate", "Small"),
                                qsTranslate("GenerateSettingTranslate", "Medium"),
                                qsTranslate("GenerateSettingTranslate", "Large"),
                                qsTranslate("GenerateSettingTranslate", "Extra large")
                            ],
                            "default": 1
                        },
                        {
                            "key": "view_mode",
                            "name": qsTranslate("GenerateSettingTranslate", "Default view:"),
                            "type": "combobox",
                            "items": {
                                "values": [
                                    qsTranslate("GenerateSettingTranslate", "Icon"),
                                    qsTranslate("GenerateSettingTranslate", "List")
                                ],
                                "keys": [
                                    1, 2
                                ]
                            },
                            "default": 1
                        },
                        {
                            "key": "hover_box",
                            "text": qsTranslate("GenerateSettingTranslate", "Show hover highlight box"),
                            "type": "checkbox",
                            "default": true
                        },
                        {
                            "key": "show_sidebar",
                            "text": qsTranslate("GenerateSettingTranslate", "Show sidebar"),
                            "type": "checkbox",
                            "default": true
                        }
                    ]
                },
                {
                    "key": "hidden_files",
                    "name": qsTranslate("GenerateSettingTranslate", "Hidden files"),
                    "options": [
                        {
                            "key": "show_hidden",
                            "text": qsTranslate("GenerateSettingTranslate", "Show hidden files"),
                            "type": "checkbox",
                            "default": false
                        },
                        {
                            "key": "hide_suffix",
                            "text": qsTranslate("GenerateSettingTranslate", "Hide file extension when rename"),
                            "type": "checkbox",
                            "default": true
                        }

                    ]
                }

            ]
        },
        {
            "key": "advance",
            "name": qsTranslate("GenerateSettingTranslate", "Advanced"),
            "groups": [
                {
                  "key": "index",
                  "name": qsTranslate("GenerateSettingTranslate", "Index"),
                  "options": [
                    {
                            "key": "index_internal",
                            "text": qsTranslate("GenerateSettingTranslate", "Auto index internal disk"),
                            "type": "checkbox",
                            "default": true
                    },
                    {
                            "key": "index_external",
                            "text": qsTranslate("GenerateSettingTranslate", "Index external storage device after connected to computer"),
                            "type": "checkbox",
                            "default": false
                    }
                    ]
                },
                {
                    "key": "items_in_sidebar",
                    "name": qsTranslate("GenerateSettingTranslate", "Items on sidebar pane"),
                    "options": [
                        {
                            "key": "recent",
                            "text": qsTranslate("GenerateSettingTranslate", "Recent"),
                            "type": "checkbox",
                            "default": true
                        },
                        {
                            "key": "home",
                            "text": qsTranslate("GenerateSettingTranslate", "Home"),
                            "type": "checkbox",
                            "default": true
                        },
                        {
                            "key": "desktop",
                            "text": qsTranslate("GenerateSettingTranslate", "Desktop"),
                            "type": "checkbox",
                            "default": true
                        },
                        {
                            "key": "videos",
                            "text": qsTranslate("GenerateSettingTranslate", "Videos"),
                            "type": "checkbox",
                            "default": true
                        },
                        {
                            "key": "music",
                            "text": qsTranslate("GenerateSettingTranslate", "Music"),
                            "type": "checkbox",
                            "default": true
                        },
                        {
                            "key": "pictures",
                            "text": qsTranslate("GenerateSettingTranslate", "Pictures"),
                            "type": "checkbox",
                            "default": true
                        },
                        {
                            "key": "documents",
                            "text": qsTranslate("GenerateSettingTranslate", "Documents"),
                            "type": "checkbox",
                            "default": true
                        },
                        {
                            "key": "downloads",
                            "text": qsTranslate("GenerateSettingTranslate", "Downloads"),
                            "type": "checkbox",
                            "default": true
                        },
                        {
                            "key": "trash",
                            "text": qsTranslate("GenerateSettingTranslate", "Trash"),
                            "type": "checkbox",
                            "default": true
                        },
                        {
                            "key": "computer",
                            "text": qsTranslate("GenerateSettingTranslate", "Computer"),
                            "type": "checkbox",
                            "default": true
                        },
                        {
                            "key": "network",
                            "text": qsTranslate("GenerateSettingTranslate", "Network"),
                            "type": "checkbox",
                            "default": true
                        },
                        {
                            "key": "tags",
                            "text": qsTranslate("GenerateSettingTranslate", "Added tags"),
                            "type": "checkbox",
                            "default": true
                        }
                    ]
                },
                {
                    "key": "search",
                    "name": "",
                    "options": [
                        {
                            "key": "show_hidden",
                            "text": qsTranslate("GenerateSettingTranslate", "Show hidden files in search results"),
                            "type": "checkbox",
                            "default": false,
                            "hide": true
                        }
                    ]
                },
                {
                    "key": "preview",
                    "name": qsTranslate("GenerateSettingTranslate", "Preview"),
                    "options": [
                        {
                            "key": "file_thumbnail_preview",
                            "text": qsTranslate("GenerateSettingTranslate", "Show file thumbnails"),
                            "type": "checkbox",
                            "default": true
                        },
                        {
                            "key": "optical_remote_thumbnail_preview",
                            "text": qsTranslate("GenerateSettingTranslate", "Show thumbnails on optical discs and remote locations"),
                            "type": "checkbox",
                            "default": false
                        },
                        {
                            "key": "compress_file_preview",
                            "text": qsTranslate("GenerateSettingTranslate", "Compress file preview"),
                            "type": "checkbox",
                            "default": false
                        },
                        {
                            "key": "text_file_preview",
                            "text": qsTranslate("GenerateSettingTranslate", "Text preview"),
                            "type": "checkbox",
                            "default": true
                        },
                        {
                            "key": "document_file_preview",
                            "text": qsTranslate("GenerateSettingTranslate", "Document preview"),
                            "type": "checkbox",
                            "default": true
                        },
                        {
                            "key": "image_file_preview",
                            "text": qsTranslate("GenerateSettingTranslate", "Image preview"),
                            "type": "checkbox",
                            "default": true
                        },
                        {
                            "key": "video_file_preview",
                            "text": qsTranslate("GenerateSettingTranslate", "Video preview"),
                            "type": "checkbox",
                            "default": true
                        }
                    ]
                },
                {
                    "key": "mount",
                    "name": qsTranslate("GenerateSettingTranslate", "Mount"),
                    "options": [
                        {
                            "key": "auto_mount",
                            "text": qsTranslate("GenerateSettingTranslate", "Auto mount"),
                            "type": "mountCheckBox",
                            "default": true
                        },
                        {
                            "key": "auto_mount_and_open",
                            "text": qsTranslate("GenerateSettingTranslate", "Open after auto mount"),
                            "type": "openCheckBox",
                            "default": false
                        }
                    ]
                },
                {
                    "key": "dialog",
                    "name": qsTranslate("GenerateSettingTranslate", "Dialog"),
                    "options": [
                        {
                            "key": "default_chooser_dialog",
                            "text": qsTranslate("GenerateSettingTranslate", "Use the file chooser dialog of Deepin File Manager"),
                            "type": "checkbox",
                            "default": true
                        }
                    ]
                },
                {
                    "key": "other",
                    "name": qsTranslate("GenerateSettingTranslate", "Other"),
                    "options": [
                        {
                            "key": "hide_my_directories",
                            "text": qsTranslate("GenerateSettingTranslate", "Hide my directories"),
                            "type": "checkbox",
                            "default": false
                        },
                        {
                            "key": "hide_system_partition",
                            "text": qsTranslate("GenerateSettingTranslate", "Hide system disk"),
                            "type": "checkbox",
                            "default": false
                        },
                        {
                            "key": "show_crumbbar_clickable_area",
                            "text": "Show crumb bar clickable area",
                            "type": "checkbox",
                            "default": false,
                            "hide": true
                        }
                    ]
                }
            ]
        }

      ]
}
