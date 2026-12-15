import hashlib
import random
import time
import uuid
import requests
import os
from typing import Callable, Optional

# 目标目录
notify_dir = "main/tone_res"

notify_dict = {
    "wifi_ap_not_found": "抱歉,我没有找到您要连接的WiFi。可能是5G网络,建议您切换到2.4G网络再试一下哦",
    "wifi_connect": "太好了!WiFi连接成功,现在您可以开始使用了",
    "wifi_failed": "抱歉,WiFi连接没有成功。让我们重新试一次好吗?",
    "wifi_server_error": "看起来当前WiFi网络不太稳定,建议您检查一下网络连接",
    "wifi_sta_auth_failed": "WiFi密码似乎不太对,请您再仔细检查一下密码",
    "ota_start": "系统正在升级中，请稍等片刻",
    "ota_failed": "升级遇到了一些问题，建议您重启设备后重试",
    "ota_success": "升级已经完成啦！请重启设备以使用新功能",
    "device_not_bind": "我还没被配置，请打开小程序配置网络哦"
}

class AihaTTS:
    def __init__(self, production_id: str, device_id: str):
        self.production_id = production_id
        self.tts_callback = None
        self.base_url = "http://aigo.8ms.xyz:8099/dsse/tts/url_ret/"
        self.device_id = device_id
        
    def _get_device_id(self) -> str:
        """获取设备ID，使用MAC地址作为设备ID"""
        return self.device_id
    
    def _add_sign(self, headers: dict) -> None:
        """添加签名信息到请求头"""
        timestamp = str(int(time.time() * 1000))  # 毫秒时间戳
        nonce = str(random.randint(0, 99999))
        device_id = self._get_device_id()
        
        # 计算签名
        sign_str = f"{self.production_id}{device_id}{timestamp}{nonce}"
        sign = hashlib.md5(sign_str.encode()).hexdigest()
        
        # 添加请求头
        headers.update({
            "deviceId": device_id,
            "sign": sign,
            "nonce": nonce,
            "timestamp": timestamp
        })
    
    def set_callback(self, callback: Callable[[str, Optional[object]], None]) -> None:
        """设置TTS回调函数"""
        self.tts_callback = callback
    
    def request_tts(self, text: str, user_data: Optional[object] = None) -> None:
        """请求TTS服务"""
        url = f"{self.base_url}{self._get_device_id()}"
        
        headers = {
            "User-Agent": "CATEYES",
            "Connection": "keep-alive",
            "Content-Type": "text/plain; charset=utf-8"
        }
        
        # 添加签名
        self._add_sign(headers)
        
        try:
            # 将文本转换为UTF-8编码
            text_encoded = text.encode('utf-8')
            response = requests.post(url, headers=headers, data=text_encoded, timeout=2)
            
            if response.status_code == 200:
                # 解析响应数据
                data = response.json()
                if "data" in data and self.tts_callback:
                    self.tts_callback(data["data"], user_data)
            else:
                print(f"TTS request failed with status code: {response.status_code}")
                
        except Exception as e:
            print(f"TTS request error: {str(e)}")

def download_audio(url: str, filename: str) -> bool:
    """下载音频文件"""
    try:
        response = requests.get(url, timeout=10)
        if response.status_code == 200:
            # 确保目录存在
            os.makedirs(notify_dir, exist_ok=True)
            
            # 保存文件
            filepath = os.path.join(notify_dir, filename)
            with open(filepath, 'wb') as f:
                f.write(response.content)
            print(f"Successfully downloaded: {filepath}")
            return True
        else:
            print(f"Failed to download audio: {response.status_code}")
            return False
    except Exception as e:
        print(f"Error downloading audio: {str(e)}")
        return False

def tts_callback(url: str, user_data: object) -> None:
    """TTS回调函数"""
    if user_data and isinstance(user_data, str):
        filename = f"{user_data}.mp3"
        download_audio(url, filename)
    else:
        print(f"Invalid user data: {user_data}")

# 使用示例
if __name__ == "__main__":
    # 创建TTS实例
    tts = AihaTTS("c3XIPXBase", "28372f4cc408")
    
    # 设置回调函数
    tts.set_callback(tts_callback)
    
    # 遍历notify_dict，为每个提示生成TTS音频
    for key, text in notify_dict.items():
        print(f"Processing: {key}")
        tts.request_tts(text, key)
        time.sleep(1)  # 添加延时避免请求过快 