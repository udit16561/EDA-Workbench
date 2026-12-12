"""PyTorch CPU build verification. Run separately: python -m pytest -m torch"""
from __future__ import annotations

import os

import pytest

pytestmark = pytest.mark.torch


def test_torch_is_cpu_build_and_computes():
    import torch

    assert "+cu" not in torch.__version__, "a CUDA build was installed; the plan requires the CPU build"
    assert not torch.cuda.is_available() or os.environ.get("EDA_ALLOW_CUDA")
    x = torch.arange(12, dtype=torch.float32).reshape(3, 4)
    assert (x @ x.T).sum().item() == 1134.0  # |column sums|^2 = 12^2 + 15^2 + 18^2 + 21^2


def test_torch_autograd_and_small_training_loop():
    import torch

    torch.manual_seed(0)
    X = torch.randn(256, 4)
    y = X @ torch.tensor([1.0, -2.0, 0.5, 3.0]) + 0.1 * torch.randn(256)
    model = torch.nn.Linear(4, 1)
    opt = torch.optim.SGD(model.parameters(), lr=0.1)
    for _ in range(200):
        opt.zero_grad()
        loss = torch.nn.functional.mse_loss(model(X).squeeze(1), y)
        loss.backward()
        opt.step()
    assert loss.item() < 0.05
    torch.testing.assert_close(model.weight.detach().squeeze(), torch.tensor([1.0, -2.0, 0.5, 3.0]), atol=0.05, rtol=0)
